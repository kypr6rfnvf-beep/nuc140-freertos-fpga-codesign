#!/usr/bin/env python3
"""Static Cortex-M0 function analyzer and NUC140 UART/window timing planner.

Two independent modes (can be run together or separately):
  1. Static ELF analysis (--elf <file.elf> --func <name>):
     Disassembles a function via arm-none-eabi-objdump, estimates Cortex-M0
     architectural cycles, detects loops, and flags expensive software helpers
     such as __aeabi_uidivmod / __udivsi3 / soft-float routines.
  2. UART & window budget planner (--window-ms <ms> --bytes <n> [--cpu-us <us>]):
     Computes exact NUC140 Mode 0 / Mode 2 baud dividers, wire time, polling
     stall time (accounting for the 16-byte UART1 TX FIFO), and PASS/FAIL
     verdicts for polling vs single-buffered PDMA vs double-buffered tx[2] PDMA.

Note: Static instruction analysis cannot know dynamic loop counts, branch
histories, flash wait states, or ISR preemption. Always verify final WCET on
the NUC140 with a GPIO toggle + oscilloscope or a 1 MHz TIMER1->TDR stopwatch.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from dataclasses import dataclass, field

FUNC_HEADER_RE = re.compile(r"^([0-9a-fA-F]+)\s+<([^>]+)>:$")
INSN_RE = re.compile(
    r"^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F ]+?)\t([a-zA-Z0-9_.]+)(?:\t(.*))?$"
)
TARGET_RE = re.compile(r"([0-9a-fA-F]+)\s+<([^>+]+)(?:\+0x[0-9a-fA-F]+)?>")
REG_LIST_RE = re.compile(r"\{([^}]+)\}")

COND_BRANCHES = {
    "beq", "bne", "bcs", "bhs", "bcc", "blo", "bmi", "bpl",
    "bvs", "bvc", "bhi", "bls", "bge", "blt", "bgt", "ble",
}
LOAD_STORE_MNEMONICS = {
    "ldr", "ldrh", "ldrb", "ldrsh", "ldrsb",
    "str", "strh", "strb",
}
MULTI_MEM_MNEMONICS = {"push", "pop", "ldm", "ldmia", "stm", "stmia"}

EXPENSIVE_HELPERS = (
    "__aeabi_uidiv",
    "__aeabi_idiv",
    "__aeabi_uldiv",
    "__aeabi_ldiv",
    "__udivsi3",
    "__divsi3",
    "__udivdi3",
    "__divdi3",
    "__aeabi_f",
    "__aeabi_d",
    "__addsf3",
    "__subsf3",
    "__mulsf3",
    "__divsf3",
    "__adddf3",
    "__subdf3",
    "__muldf3",
    "__divdf3",
    "memcpy",
    "memset",
    "memmove",
)

STANDARD_BAUDS = (9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600, 1000000)


@dataclass
class Instruction:
    addr: int
    mnemonic: str
    operands: str

    @property
    def base_mnemonic(self) -> str:
        return self.mnemonic.split(".")[0].lower()


@dataclass
class FunctionInfo:
    name: str
    start_addr: int
    insns: list[Instruction] = field(default_factory=list)


@dataclass
class LoopInfo:
    start_addr: int
    end_addr: int
    body_insns: int
    cycles_min: int
    cycles_max: int


@dataclass
class CallInfo:
    target: str
    sites: int
    is_tail: bool
    is_hotspot: bool


def count_reg_list(operands: str) -> int:
    match = REG_LIST_RE.search(operands)
    if not match:
        return 1
    total = 0
    for token in match.group(1).split(","):
        token = token.strip()
        if "-" in token:
            lo, hi = token.split("-", 1)
            lo_num = _reg_index(lo.strip())
            hi_num = _reg_index(hi.strip())
            total += max(1, hi_num - lo_num + 1)
        elif token:
            total += 1
    return max(1, total)


def _reg_index(name: str) -> int:
    aliases = {"sp": 13, "lr": 14, "pc": 15}
    low = name.lower()
    if low in aliases:
        return aliases[low]
    if low.startswith("r") and low[1:].isdigit():
        return int(low[1:])
    return 0


def insn_cycles(insn: Instruction) -> tuple[int, int]:
    """Return (min_cycles, max_cycles) using ARMv6-M (Cortex-M0) timings."""
    m = insn.base_mnemonic
    if m == "bl":
        return (4, 4)
    if m == "blx":
        return (3, 3)
    if m == "bx":
        return (3, 3)
    if m == "b":
        return (3, 3)
    if m in COND_BRANCHES:
        return (1, 3)
    if m in LOAD_STORE_MNEMONICS:
        return (2, 2)
    if m in MULTI_MEM_MNEMONICS:
        n = count_reg_list(insn.operands)
        extra = 2 if (m == "pop" and "pc" in insn.operands.lower()) else 0
        c = 1 + n + extra
        return (c, c)
    if m == "muls":
        # Cortex-M0 supports either 1-cycle (fast) or 32-cycle (small) multiplier.
        return (1, 32)
    if m in {"add", "mov"} and "pc" in insn.operands.lower().split(",")[0]:
        return (3, 3)
    if m in {"dsb", "dmb", "isb"}:
        return (4, 4)
    if m in {"cpsid", "cpsie", "mrs", "msr"}:
        return (2, 2)
    return (1, 1)


def is_hotspot_symbol(name: str) -> bool:
    return any(name.startswith(prefix) for prefix in EXPENSIVE_HELPERS)


def load_elf_functions(elf_path: str, objdump: str) -> dict[str, FunctionInfo]:
    proc = subprocess.run(
        [objdump, "-d", elf_path],
        check=False,
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError(proc.stderr.strip() or f"{objdump} failed with code {proc.returncode}")

    funcs: dict[str, FunctionInfo] = {}
    current: FunctionInfo | None = None
    for line in proc.stdout.splitlines():
        header = FUNC_HEADER_RE.match(line)
        if header:
            current = FunctionInfo(name=header.group(2), start_addr=int(header.group(1), 16))
            funcs[current.name] = current
            continue

        if current is None:
            continue

        match = INSN_RE.match(line)
        if not match:
            continue
        mnemonic = match.group(3)
        if mnemonic.startswith("."):
            # Skip literal-pool entries (.word, .short, .byte).
            continue
        operands = (match.group(4) or "").split("@")[0].strip()
        current.insns.append(
            Instruction(addr=int(match.group(1), 16), mnemonic=mnemonic, operands=operands)
        )
    return funcs


def analyze_function(fn: FunctionInfo, all_funcs: dict[str, FunctionInfo]) -> tuple[
    int, int, bool, list[LoopInfo], list[CallInfo]
]:
    c_min = 0
    c_max = 0
    has_mul = False
    addr_to_idx = {insn.addr: idx for idx, insn in enumerate(fn.insns)}
    loops: list[LoopInfo] = []
    call_map: dict[str, CallInfo] = {}

    for idx, insn in enumerate(fn.insns):
        lo, hi = insn_cycles(insn)
        c_min += lo
        c_max += hi
        m = insn.base_mnemonic
        if m == "muls":
            has_mul = True

        target_match = TARGET_RE.search(insn.operands)
        if m in {"bl", "blx"} and target_match:
            target = target_match.group(2)
            info = call_map.get(target)
            if info is None:
                call_map[target] = CallInfo(
                    target=target,
                    sites=1,
                    is_tail=False,
                    is_hotspot=is_hotspot_symbol(target),
                )
            else:
                info.sites += 1
        elif (m == "b" or m in COND_BRANCHES) and target_match:
            target_addr = int(target_match.group(1), 16)
            target_name = target_match.group(2)
            if target_name != fn.name and target_name in all_funcs:
                info = call_map.get(target_name)
                if info is None:
                    call_map[target_name] = CallInfo(
                        target=target_name,
                        sites=1,
                        is_tail=True,
                        is_hotspot=is_hotspot_symbol(target_name),
                    )
                else:
                    info.sites += 1
                    info.is_tail = True
            elif target_addr in addr_to_idx and target_addr < insn.addr:
                start_idx = addr_to_idx[target_addr]
                body = fn.insns[start_idx : idx + 1]
                l_min = sum(insn_cycles(i)[0] for i in body)
                l_max = sum(insn_cycles(i)[1] for i in body)
                loops.append(
                    LoopInfo(
                        start_addr=target_addr,
                        end_addr=insn.addr,
                        body_insns=len(body),
                        cycles_min=l_min,
                        cycles_max=l_max,
                    )
                )

    calls = sorted(call_map.values(), key=lambda c: (not c.is_hotspot, -c.sites, c.target))
    return c_min, c_max, has_mul, loops, calls


def print_elf_report(
    elf_path: str,
    func_name: str | None,
    list_funcs: bool,
    objdump: str,
    clock_mhz: float,
    iters: int,
) -> int:
    funcs = load_elf_functions(elf_path, objdump)
    if list_funcs:
        print(f"Functions in {elf_path} ({len(funcs)} total):")
        for name, info in sorted(funcs.items(), key=lambda item: item[1].start_addr):
            print(f"  0x{info.start_addr:08x}  {name} ({len(info.insns)} insns)")
        return 0

    if not func_name:
        raise ValueError("Pass --func <name> or --list-funcs with --elf.")
    if func_name not in funcs:
        matches = [n for n in sorted(funcs) if func_name.lower() in n.lower()]
        hint = f" Did you mean: {', '.join(matches[:8])}?" if matches else ""
        print(f"Function '{func_name}' not found in {elf_path}.{hint}", file=sys.stderr)
        return 1

    fn = funcs[func_name]
    c_min, c_max, has_mul, loops, calls = analyze_function(fn, funcs)
    print(f"=== Static Cortex-M0 Analysis: {fn.name} ({elf_path}) ===")
    print(f"Address       : 0x{fn.start_addr:08x}")
    print(f"Instructions  : {len(fn.insns)}")
    print(
        f"Linear pass   : {c_min}..{c_max} cycles "
        f"({c_min / clock_mhz:.2f}..{c_max / clock_mhz:.2f} us @ {clock_mhz:g} MHz)"
    )
    if iters > 1:
        print(
            f"x{iters} passes    : {c_min * iters}..{c_max * iters} cycles "
            f"({c_min * iters / clock_mhz:.2f}..{c_max * iters / clock_mhz:.2f} us, "
            "excludes callees & branch paths)"
        )
    if has_mul:
        print("Note          : contains muls (1 cycle fast / 32 cycles small Cortex-M0 option).")

    if loops:
        print(f"\nDetected backward branches (loops): {len(loops)}")
        for lp in loops:
            print(
                f"  0x{lp.start_addr:x}..0x{lp.end_addr:x}  "
                f"{lp.body_insns:3d} insns  "
                f"{lp.cycles_min}..{lp.cycles_max} cycles/iter "
                f"({lp.cycles_min / clock_mhz:.2f}..{lp.cycles_max / clock_mhz:.2f} us/iter)"
            )
    else:
        print("\nDetected backward branches (loops): none")

    if calls:
        print("\nCalls / tail-branches:")
        for call in calls:
            tag = " [HOTSPOT]" if call.is_hotspot else ""
            kind = "tail-b" if call.is_tail else "bl"
            callee = funcs.get(call.target)
            if callee is not None:
                cc_min, cc_max, _, cc_loops, cc_calls = analyze_function(callee, funcs)
                parts = [f"{len(callee.insns)} insns", f"linear {cc_min}..{cc_max} cyc"]
                if cc_loops:
                    parts.append(f"{len(cc_loops)} loop(s)")
                tails = [c.target for c in cc_calls if c.is_tail]
                if tails:
                    parts.append(f"tail -> {', '.join(tails)}")
                callee_info = ", ".join(parts)
            else:
                callee_info = "external"
            print(f"  {kind:6s} {call.target} x{call.sites} ({callee_info}){tag}")
        if any(c.is_hotspot for c in calls):
            print(
                "\nTip: Cortex-M0 has no hardware divide or FPU. Software divide/float helpers\n"
                "     inside loops dominate runtime (also try OPT=-O2 vs default OPT=-O0)."
            )
    else:
        print("\nCalls / tail-branches: none")

    print(
        "\nDisclaimer: Static scan excludes dynamic loop counts, callee execution time,\n"
        "            branch frequencies, flash wait states, and ISR preemption.\n"
        "            Verify real WCET on-target with TIMER1->TDR or GPIO + oscilloscope."
    )
    return 0


def nuc140_uart_divider(clock_hz: float, target_baud: int) -> tuple[str, int, float, float]:
    """Choose best NUC140 UART Mode 0 or Mode 2 divider for target_baud."""
    candidates: list[tuple[str, int, float, float]] = []

    brd0 = round(clock_hz / (16.0 * target_baud)) - 2
    if 0 <= brd0 <= 0xFFFF:
        actual0 = clock_hz / (16.0 * (brd0 + 2))
        err0 = abs(actual0 - target_baud) / target_baud * 100.0
        candidates.append(("Mode 0", brd0, actual0, err0))

    brd2 = round(clock_hz / target_baud) - 2
    if 0 <= brd2 <= 0xFFFF:
        actual2 = clock_hz / (brd2 + 2)
        err2 = abs(actual2 - target_baud) / target_baud * 100.0
        candidates.append(("Mode 2", brd2, actual2, err2))

    if not candidates:
        raise ValueError(f"Cannot generate {target_baud} bps from {clock_hz / 1e6:g} MHz clock.")

    # Prefer lowest error; tie-break in favor of Mode 0 (16x oversampling).
    candidates.sort(key=lambda item: (round(item[3], 6), 0 if item[0] == "Mode 0" else 1))
    return candidates[0]


def _verdict(used_ms: float, window_ms: float, headroom: float) -> str:
    if used_ms > window_ms:
        return "FAIL (overrun)"
    if used_ms > window_ms * headroom:
        return f"TIGHT (>{headroom * 100:.0f}% of window)"
    return "PASS"


def print_budget_report(
    window_ms: float,
    num_bytes: int,
    baud: int,
    cpu_us: float,
    fifo_bytes: int,
    bits_per_byte: int,
    clock_mhz: float,
    headroom: float,
    pdma_setup_us: float = 5.0,
) -> int:
    clock_hz = clock_mhz * 1_000_000.0
    mode, brd, actual_baud, err_pct = nuc140_uart_divider(clock_hz, baud)
    byte_us = (bits_per_byte / actual_baud) * 1_000_000.0
    tx_ms = (num_bytes * byte_us) / 1000.0
    poll_wait_ms = (max(0, num_bytes - fifo_bytes) * byte_us) / 1000.0
    cpu_ms = cpu_us / 1000.0
    setup_ms = pdma_setup_us / 1000.0

    poll_total_ms = cpu_ms + poll_wait_ms
    pdma_single_ms = cpu_ms + setup_ms + tx_ms
    pdma_double_ms = max(cpu_ms + setup_ms, tx_ms)

    print("=== NUC140 UART & Window Timing Budget ===")
    print(f"Window (T_window)   : {window_ms:.3f} ms")
    print(f"Payload             : {num_bytes} bytes ({bits_per_byte} bits/byte, FIFO={fifo_bytes} B)")
    print(
        f"UART clock / baud   : {clock_mhz:g} MHz -> {mode}, BRD={brd}, "
        f"actual={actual_baud:.0f} bps (err {err_pct:.2f}%)"
    )
    print(f"Byte time           : {byte_us:.2f} us/byte")
    print(f"Wire time (T_tx)    : {tx_ms:.3f} ms ({tx_ms / window_ms * 100:.1f}% of window)")
    print(f"CPU (DSP + format)  : {cpu_ms:.3f} ms ({cpu_ms / window_ms * 100:.1f}% of window)")
    print()
    print(
        f"No TX PDMA (poll)   : {poll_total_ms:.3f} ms CPU "
        f"(stall={poll_wait_ms:.3f} ms)  -> {_verdict(poll_total_ms, window_ms, headroom)}"
    )
    print(
        f"PDMA, 1x tx buffer  : {pdma_single_ms:.3f} ms total "
        f"(CPU={cpu_ms + setup_ms:.3f} ms) -> {_verdict(pdma_single_ms, window_ms, headroom)}"
    )
    print(
        f"PDMA, 2x tx[2] buf  : {pdma_double_ms:.3f} ms max stage "
        f"(CPU={cpu_ms + setup_ms:.3f} ms, T_tx={tx_ms:.3f} ms) "
        f"-> {_verdict(pdma_double_ms, window_ms, headroom)}"
    )

    if tx_ms > window_ms * headroom:
        print("\nBaud-rate recommendations (targeting "
              f"T_tx <= {headroom * 100:.0f}% of T_window = {window_ms * headroom:.3f} ms):")
        found = False
        for cand in STANDARD_BAUDS:
            if cand <= baud:
                continue
            cmode, cbrd, cactual, cerr = nuc140_uart_divider(clock_hz, cand)
            ctx_ms = (num_bytes * bits_per_byte / cactual) * 1000.0
            if ctx_ms <= window_ms * headroom:
                print(
                    f"  {cand:7d} bps ({cmode}, BRD={cbrd:3d}, actual={cactual:.0f}, "
                    f"err={cerr:.2f}%) -> T_tx = {ctx_ms:.3f} ms"
                )
                found = True
                break
        if not found:
            print("  Even 1,000,000 bps exceeds the target; switch to binary, decimate, or widen T_window.")

    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Analyze Cortex-M0 .elf function timing hotspots and NUC140 UART window budgets."
    )
    parser.add_argument("--elf", help="Path to compiled ARM Cortex-M0 ELF file")
    parser.add_argument("--func", help="Function name to analyze in --elf")
    parser.add_argument("--list-funcs", action="store_true", help="List all functions in --elf")
    parser.add_argument("--objdump", default="arm-none-eabi-objdump", help="objdump binary path")
    parser.add_argument("--iters", type=int, default=1, help="Multiply linear estimate by N passes")
    parser.add_argument("--clock-mhz", type=float, default=48.0, help="CPU/UART clock in MHz (default: 48)")

    parser.add_argument("--window-ms", type=float, help="Window period T_window in ms")
    parser.add_argument("--bytes", type=int, dest="num_bytes", help="Worst-case TX payload bytes per window")
    parser.add_argument("--baud", type=int, default=115200, help="Target UART baud rate (default: 115200)")
    parser.add_argument("--cpu-us", type=float, default=0.0, help="Measured DSP+format CPU time in us")
    parser.add_argument("--fifo", type=int, default=16, help="UART TX FIFO depth in bytes (default: 16)")
    parser.add_argument("--bits-per-byte", type=int, default=10, help="Bits per UART byte (8N1=10)")
    parser.add_argument(
        "--headroom",
        type=float,
        default=0.75,
        help="Target max fraction of T_window before warning TIGHT (default: 0.75)",
    )
    args = parser.parse_args()

    ran_anything = False
    rc = 0

    if args.elf:
        ran_anything = True
        try:
            rc |= print_elf_report(
                elf_path=args.elf,
                func_name=args.func,
                list_funcs=args.list_funcs,
                objdump=args.objdump,
                clock_mhz=args.clock_mhz,
                iters=max(1, args.iters),
            )
        except (RuntimeError, ValueError) as exc:
            print(f"Error: {exc}", file=sys.stderr)
            return 1

    if args.window_ms is not None or args.num_bytes is not None:
        if args.window_ms is None or args.num_bytes is None:
            print("Error: --window-ms and --bytes must be passed together.", file=sys.stderr)
            return 2
        if args.window_ms <= 0 or args.num_bytes < 0 or args.baud <= 0 or args.clock_mhz <= 0:
            print("Error: timing parameters must be positive.", file=sys.stderr)
            return 2
        if ran_anything:
            print()
        ran_anything = True
        try:
            rc |= print_budget_report(
                window_ms=args.window_ms,
                num_bytes=args.num_bytes,
                baud=args.baud,
                cpu_us=args.cpu_us,
                fifo_bytes=args.fifo,
                bits_per_byte=args.bits_per_byte,
                clock_mhz=args.clock_mhz,
                headroom=args.headroom,
            )
        except ValueError as exc:
            print(f"Error: {exc}", file=sys.stderr)
            return 1

    if not ran_anything:
        parser.print_help()
        return 2
    return rc


if __name__ == "__main__":
    sys.exit(main())
