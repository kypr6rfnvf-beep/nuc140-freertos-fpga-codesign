(() => {
  'use strict';

  // --- Constants matching examples/oscilloscope.c ---
  const ADC_MAX_COUNTS = 4095;
  const RING_CAPACITY = 32768;
  const H_DIVS = 10;
  const V_DIVS = 8;
  const CONSOLE_MAX_LINES = 80;
  const PERSIST_FRAMES = 8;

  // --- DOM Elements ---
  const el = {
    statusDot: document.getElementById('status-dot'),
    baudSelect: document.getElementById('baud-select'),
    btnConnect: document.getElementById('btn-connect'),
    btnDemo: document.getElementById('btn-demo'),
    btnRunStop: document.getElementById('btn-run-stop'),
    btnCursors: document.getElementById('btn-cursors'),
    btnClear: document.getElementById('btn-clear'),
    btnExportCsv: document.getElementById('btn-export-csv'),
    btnExportPng: document.getElementById('btn-export-png'),
    btnMinimize: document.getElementById('btn-minimize'),
    btnMaximize: document.getElementById('btn-maximize'),
    btnRestoreFloat: document.getElementById('btn-restore-float'),
    appShell: document.querySelector('.app-shell'),
    compatBanner: document.getElementById('compat-banner'),

    measVpp: document.getElementById('meas-vpp'),
    measVmin: document.getElementById('meas-vmin'),
    measVmax: document.getElementById('meas-vmax'),
    measVavg: document.getElementById('meas-vavg'),
    measVrms: document.getElementById('meas-vrms'),
    measFreq: document.getElementById('meas-freq'),
    measDuty: document.getElementById('meas-duty'),
    measRate: document.getElementById('meas-rate'),

    canvasWrap: document.getElementById('canvas-wrap'),
    canvas: document.getElementById('scope-canvas'),
    badgeTimebase: document.getElementById('badge-timebase'),
    badgeVdiv: document.getElementById('badge-vdiv'),
    badgeTrig: document.getElementById('badge-trig'),
    badgeState: document.getElementById('badge-state'),
    cursorReadout: document.getElementById('cursor-readout'),

    statPort: document.getElementById('stat-port'),
    statSamples: document.getElementById('stat-samples'),
    statDropped: document.getElementById('stat-dropped'),
    statLatest: document.getElementById('stat-latest'),
    btnToggleConsole: document.getElementById('btn-toggle-console'),
    serialConsole: document.getElementById('serial-console'),

    demoWave: document.getElementById('demo-wave'),
    demoFreq: document.getElementById('demo-freq'),
    demoAmp: document.getElementById('demo-amp'),
    demoNoise: document.getElementById('demo-noise'),

    timeDiv: document.getElementById('time-div'),
    sampleRate: document.getElementById('sample-rate'),
    horizPos: document.getElementById('horiz-pos'),

    vDiv: document.getElementById('v-div'),
    vOffset: document.getElementById('v-offset'),
    vref: document.getElementById('vref'),
    unitMode: document.getElementById('unit-mode'),
    btnFit: document.getElementById('btn-fit'),
    btnResetV: document.getElementById('btn-reset-v'),

    trigMode: document.getElementById('trig-mode'),
    trigEdge: document.getElementById('trig-edge'),
    trigLevel: document.getElementById('trig-level'),
    trigLevelLabel: document.getElementById('trig-level-label'),
    btnTrig50: document.getElementById('btn-trig-50'),

    traceStyle: document.getElementById('trace-style'),
    chkPersist: document.getElementById('chk-persist'),
    chkCursors: document.getElementById('chk-cursors'),
  };

  const ctx = el.canvas.getContext('2d');

  // --- Ring Buffer & Acquisition State ---
  const ring = new Uint16Array(RING_CAPACITY);
  let ringHead = 0; // next write index
  let totalSamples = 0;
  let droppedLines = 0;
  let latestRaw = null;

  // Snapshot buffer displayed on canvas
  let displaySamples = new Float32Array(0);
  let displayTriggered = false;
  let persistHistory = [];
  let lastTriggerSampleSeq = 0;
  let lastTriggerTimeMs = 0;
  let skipFirstSerialLine = false;

  // Connection state
  let serialPort = null;
  let serialReader = null;
  let serialClosing = false;
  let demoTimer = null;
  let demoPhase = 0;
  let running = false;
  let sourceMode = 'none'; // 'none' | 'serial' | 'demo'

  // Rate tracking
  let rateWindowSamples = 0;
  let rateLastTime = performance.now();
  let measuredRate = 0;

  // Console state
  let consoleVisible = false;
  let viewMode = 'normal'; // 'normal' | 'minimized' | 'maximized'
  const consoleLines = [];

  function setViewMode(nextMode) {
    viewMode = viewMode === nextMode ? 'normal' : nextMode;
    el.appShell.classList.toggle('scope-minimized', viewMode === 'minimized');
    el.appShell.classList.toggle('scope-maximized', viewMode === 'maximized');
    el.btnMinimize.classList.toggle('active', viewMode === 'minimized');
    el.btnMaximize.classList.toggle('active', viewMode === 'maximized');
    el.btnMinimize.textContent = viewMode === 'minimized' ? 'Restore' : 'Minimize';
    el.btnMaximize.textContent = viewMode === 'maximized' ? 'Restore' : 'Maximize';
    el.btnRestoreFloat.classList.toggle('hidden', viewMode === 'normal');

    if (viewMode === 'minimized' && !consoleVisible) {
      consoleVisible = true;
      el.serialConsole.classList.remove('hidden');
      el.btnToggleConsole.textContent = 'Hide Raw UART';
    }
    requestAnimationFrame(renderScope);
  }

  // Scope Settings
  const settings = {
    timeDivMs: 20,
    sampleRateHz: 1000,
    horizPos: 0.25,
    vDiv: 0.5,
    vOffset: -1.65,
    vref: 3.3,
    unitMode: 'volts',
    trigMode: 'roll',
    trigEdge: 'rising',
    trigLevelV: 1.65,
    traceStyle: 'vectors',
    persist: false,
    cursors: false,
  };

  // Interactive Cursors (normalized 0..1 of canvas width/height)
  const cursors = {
    t1: 0.25,
    t2: 0.75,
    v1: 0.25,
    v2: 0.75,
    nextPlace: 't1',
    dragging: null, // 't1' | 't2' | 'v1' | 'v2' | 'trig' | null
  };

  // --- Compatibility Check ---
  function checkCompatibility() {
    const msgs = [];
    if (!window.isSecureContext) {
      msgs.push(
        'Web Serial requires a secure context (<code>http://localhost</code> or <code>https://</code>). Run <code>make scope</code> and open <code>http://127.0.0.1:8000/</code>.'
      );
    }
    if (!('serial' in navigator)) {
      msgs.push(
        'This browser does not support the Web Serial API. Use Chrome or Edge for live UART hardware, or click <strong>Demo Signal</strong> to test the oscilloscope.'
      );
      el.btnConnect.disabled = true;
    }
    if (msgs.length > 0) {
      el.compatBanner.innerHTML = msgs.join('<br>');
      el.compatBanner.classList.remove('hidden');
    } else {
      el.compatBanner.classList.add('hidden');
    }
  }

  // --- Helper Conversions ---
  function countsToVolts(counts) {
    return (counts / ADC_MAX_COUNTS) * settings.vref;
  }

  function voltsToCounts(volts) {
    return (volts / settings.vref) * ADC_MAX_COUNTS;
  }

  function formatVoltOrCount(volts) {
    if (settings.unitMode === 'counts') {
      return `${Math.round(voltsToCounts(volts))}`;
    }
    return `${volts.toFixed(2)} V`;
  }

  function getWindowSampleCount() {
    const totalTimeSec = (settings.timeDivMs * H_DIVS) / 1000;
    return Math.max(8, Math.min(RING_CAPACITY - 16, Math.round(totalTimeSec * settings.sampleRateHz)));
  }

  // --- Ring Buffer Operations ---
  function pushSample(adcValue, logText) {
    const clamped = Math.max(0, Math.min(ADC_MAX_COUNTS, adcValue | 0));
    ring[ringHead] = clamped;
    ringHead = (ringHead + 1) % RING_CAPACITY;
    totalSamples++;
    rateWindowSamples++;
    latestRaw = clamped;

    if (consoleVisible && logText !== undefined) {
      appendConsole(logText);
    }
  }

  function readRecentSample(backOffset) {
    // backOffset = 0 is most recent sample, 1 is previous, etc.
    const idx = (ringHead - 1 - backOffset + RING_CAPACITY) % RING_CAPACITY;
    return ring[idx];
  }

  function clearBuffer() {
    ring.fill(0);
    ringHead = 0;
    totalSamples = 0;
    droppedLines = 0;
    latestRaw = null;
    displaySamples = new Float32Array(0);
    displayTriggered = false;
    persistHistory = [];
    lastTriggerSampleSeq = 0;
    lastTriggerTimeMs = 0;
    consoleLines.length = 0;
    el.serialConsole.textContent = '';
    updateStatsUI();
    clearMeasurementsUI();
  }

  function appendConsole(line) {
    consoleLines.push(line);
    if (consoleLines.length > CONSOLE_MAX_LINES) {
      consoleLines.shift();
    }
  }

  // --- Trigger Engine ---
  function acquireDisplayFrame() {
    if (!running || totalSamples < 4) return;

    const winLen = getWindowSampleCount();
    const available = Math.min(totalSamples, RING_CAPACITY - 2);
    if (available < 4) return;

    // Continuous Roll mode: smoothly streams newest samples without jumping until Freeze is clicked
    if (settings.trigMode === 'roll') {
      const count = Math.min(winLen, available);
      const frame = new Float32Array(count);
      for (let i = 0; i < count; i++) {
        frame[i] = readRecentSample(count - 1 - i);
      }
      commitFrame(frame, false);
      setStateBadge('LIVE', 'triggered');
      return;
    }

    const trigIdxInWin = Math.round(settings.horizPos * (winLen - 1));
    const afterTrigCount = winLen - 1 - trigIdxInWin;
    const beforeTrigCount = trigIdxInWin;

    const trigCounts = voltsToCounts(settings.trigLevelV);
    const hysteresis = Math.max(32, ADC_MAX_COUNTS * 0.02);
    const rising = settings.trigEdge === 'rising';

    let foundBackOffset = -1;
    // Search backwards from backOffset = afterTrigCount up to available - beforeTrigCount - 2
    const maxSearchBack = Math.min(available - beforeTrigCount - 2, winLen * 3);

    for (let back = afterTrigCount; back <= maxSearchBack; back++) {
      // Sample at trigger point is `curr`, previous sample is `prev` (back + 1)
      const curr = readRecentSample(back);
      const prev = readRecentSample(back + 1);
      const sampleSeq = totalSamples - back;

      if (sampleSeq <= lastTriggerSampleSeq) {
        break; // Already displayed this trigger event
      }

      if (rising) {
        if (prev < trigCounts - hysteresis && curr >= trigCounts) {
          foundBackOffset = back;
          break;
        }
      } else {
        if (prev > trigCounts + hysteresis && curr <= trigCounts) {
          foundBackOffset = back;
          break;
        }
      }
    }

    if (foundBackOffset >= 0) {
      lastTriggerSampleSeq = totalSamples - foundBackOffset;
      lastTriggerTimeMs = performance.now();
      const frame = new Float32Array(winLen);
      for (let i = 0; i < winLen; i++) {
        const offsetFromNewest = foundBackOffset + afterTrigCount - i;
        frame[i] = offsetFromNewest >= 0 && offsetFromNewest < available
          ? readRecentSample(offsetFromNewest)
          : NaN;
      }
      commitFrame(frame, true);

      if (settings.trigMode === 'single') {
        setRunning(false);
        setStateBadge('SINGLE TRIG', 'triggered');
      } else {
        setStateBadge('TRIGGERED', 'triggered');
      }
      return;
    }

    // No new trigger found on this animation frame:
    // Hold the last triggered frame briefly (like a real DSO) before falling back to Auto roll
    const windowMs = settings.timeDivMs * H_DIVS;
    const autoRollTimeoutMs = Math.max(450, windowMs * 1.5);
    if (displayTriggered && (performance.now() - lastTriggerTimeMs) < autoRollTimeoutMs) {
      return;
    }

    if (settings.trigMode === 'auto') {
      const count = Math.min(winLen, available);
      const frame = new Float32Array(count);
      for (let i = 0; i < count; i++) {
        frame[i] = readRecentSample(count - 1 - i);
      }
      commitFrame(frame, false);
      setStateBadge('AUTO', 'waiting');
    } else {
      setStateBadge('WAIT TRIG', 'waiting');
    }
  }

  function commitFrame(frame, triggered) {
    if (settings.persist && displaySamples.length > 0) {
      persistHistory.push(displaySamples);
      if (persistHistory.length > PERSIST_FRAMES) {
        persistHistory.shift();
      }
    } else if (!settings.persist) {
      persistHistory = [];
    }
    displaySamples = frame;
    displayTriggered = triggered;
  }

  // --- Measurements ---
  function computeMeasurements(samples) {
    if (!samples || samples.length < 2) {
      clearMeasurementsUI();
      return;
    }

    let minC = Infinity;
    let maxC = -Infinity;
    let sumC = 0;
    let sumSqV = 0;
    let validCount = 0;

    for (let i = 0; i < samples.length; i++) {
      const c = samples[i];
      if (Number.isNaN(c)) continue;
      if (c < minC) minC = c;
      if (c > maxC) maxC = c;
      sumC += c;
      const v = countsToVolts(c);
      sumSqV += v * v;
      validCount++;
    }

    if (validCount < 2) {
      clearMeasurementsUI();
      return;
    }

    const vmin = countsToVolts(minC);
    const vmax = countsToVolts(maxC);
    const vpp = vmax - vmin;
    const vavg = countsToVolts(sumC / validCount);
    const vrms = Math.sqrt(sumSqV / validCount);

    el.measVpp.textContent = formatVoltOrCount(vpp);
    el.measVmin.textContent = formatVoltOrCount(vmin);
    el.measVmax.textContent = formatVoltOrCount(vmax);
    el.measVavg.textContent = formatVoltOrCount(vavg);
    el.measVrms.textContent = settings.unitMode === 'counts'
      ? `${Math.round(voltsToCounts(vrms))}`
      : `${vrms.toFixed(2)} V`;

    // Frequency & Duty Cycle via midpoint crossings with hysteresis
    const ampCounts = maxC - minC;
    if (ampCounts < 20) {
      el.measFreq.textContent = '--';
      el.measDuty.textContent = '--';
      return;
    }

    const mid = (maxC + minC) * 0.5;
    const hyst = ampCounts * 0.1;
    const hiThresh = mid + hyst;
    const loThresh = mid - hyst;

    let state = samples[0] >= mid ? 1 : 0;
    const risingEdges = [];
    const fallingEdges = [];

    for (let i = 1; i < samples.length; i++) {
      const c = samples[i];
      const prev = samples[i - 1];
      if (Number.isNaN(c) || Number.isNaN(prev)) continue;

      if (state === 0 && c >= hiThresh) {
        // Linear interpolation for sub-sample precision
        const frac = c !== prev ? (mid - prev) / (c - prev) : 0;
        risingEdges.push(i - 1 + Math.max(0, Math.min(1, frac)));
        state = 1;
      } else if (state === 1 && c <= loThresh) {
        const frac = c !== prev ? (mid - prev) / (c - prev) : 0;
        fallingEdges.push(i - 1 + Math.max(0, Math.min(1, frac)));
        state = 0;
      }
    }

    if (risingEdges.length >= 2) {
      const totalPeriods = risingEdges.length - 1;
      const avgPeriodSamples =
        (risingEdges[risingEdges.length - 1] - risingEdges[0]) / totalPeriods;
      const freq = settings.sampleRateHz / avgPeriodSamples;
      el.measFreq.textContent = freq >= 1000
        ? `${(freq / 1000).toFixed(2)} kHz`
        : `${freq.toFixed(1)} Hz`;

      // Duty cycle from matched rising -> falling pairs
      let highSum = 0;
      let cycleCount = 0;
      let fIdx = 0;
      for (let r = 0; r < risingEdges.length - 1; r++) {
        const rStart = risingEdges[r];
        const rNext = risingEdges[r + 1];
        while (fIdx < fallingEdges.length && fallingEdges[fIdx] <= rStart) {
          fIdx++;
        }
        if (fIdx < fallingEdges.length && fallingEdges[fIdx] < rNext) {
          highSum += (fallingEdges[fIdx] - rStart) / (rNext - rStart);
          cycleCount++;
        }
      }
      el.measDuty.textContent = cycleCount > 0
        ? `${((highSum / cycleCount) * 100).toFixed(1)}%`
        : '--';
    } else {
      el.measFreq.textContent = '--';
      el.measDuty.textContent = '--';
    }
  }

  function clearMeasurementsUI() {
    el.measVpp.textContent = '--';
    el.measVmin.textContent = '--';
    el.measVmax.textContent = '--';
    el.measVavg.textContent = '--';
    el.measVrms.textContent = '--';
    el.measFreq.textContent = '--';
    el.measDuty.textContent = '--';
  }

  // --- Canvas Rendering ---
  function resizeCanvas() {
    const rect = el.canvasWrap.getBoundingClientRect();
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(100, Math.floor(rect.width * dpr));
    const h = Math.max(100, Math.floor(rect.height * dpr));
    if (el.canvas.width !== w || el.canvas.height !== h) {
      el.canvas.width = w;
      el.canvas.height = h;
    }
  }

  function voltageToY(volts, height) {
    // Center of screen is y = height / 2.
    // vOffset shifts the signal vertically (e.g. -1.65 V puts 1.65 V at center).
    const centerV = -settings.vOffset;
    const totalVoltsSpan = settings.vDiv * V_DIVS;
    const norm = (volts - centerV) / totalVoltsSpan; // -0.5 .. +0.5
    return height * (0.5 - norm);
  }

  function yToVoltage(y, height) {
    const centerV = -settings.vOffset;
    const totalVoltsSpan = settings.vDiv * V_DIVS;
    const norm = 0.5 - y / height;
    return centerV + norm * totalVoltsSpan;
  }

  function renderScope() {
    resizeCanvas();
    const dpr = window.devicePixelRatio || 1;
    const w = el.canvas.width;
    const h = el.canvas.height;

    // Background
    ctx.fillStyle = '#06090f';
    ctx.fillRect(0, 0, w, h);

    // Graticule Grid (10x8 divisions)
    drawGrid(w, h, dpr);

    // Ground (0 V) & Vref reference lines
    drawReferenceLine(0, '0V', 'rgba(148, 163, 184, 0.35)', w, h, dpr);
    drawReferenceLine(settings.vref, `${settings.vref.toFixed(1)}V`, 'rgba(148, 163, 184, 0.22)', w, h, dpr);

    // Persistence history traces
    if (settings.persist && persistHistory.length > 0) {
      for (let p = 0; p < persistHistory.length; p++) {
        const alpha = ((p + 1) / (persistHistory.length + 1)) * 0.28;
        drawTrace(persistHistory[p], w, h, dpr, `rgba(56, 189, 248, ${alpha.toFixed(3)})`, false);
      }
    }

    // Active Trace
    if (displaySamples.length > 0) {
      drawTrace(displaySamples, w, h, dpr, '#38bdf8', true);
    }

    // Trigger Crosshair & Level Line (hidden in continuous Roll mode)
    if (settings.trigMode !== 'roll') {
      drawTriggerMarkers(w, h, dpr);
    }

    // Interactive Cursors
    if (settings.cursors) {
      drawCursors(w, h, dpr);
    } else {
      el.cursorReadout.classList.add('hidden');
    }
  }

  function drawGrid(w, h, dpr) {
    ctx.save();
    ctx.lineWidth = Math.max(1, dpr * 0.75);

    // Major divisions
    ctx.strokeStyle = 'rgba(148, 163, 184, 0.14)';
    ctx.beginPath();
    for (let i = 1; i < H_DIVS; i++) {
      const x = Math.round((w * i) / H_DIVS) + 0.5;
      ctx.moveTo(x, 0);
      ctx.lineTo(x, h);
    }
    for (let j = 1; j < V_DIVS; j++) {
      const y = Math.round((h * j) / V_DIVS) + 0.5;
      ctx.moveTo(0, y);
      ctx.lineTo(w, y);
    }
    ctx.stroke();

    // Center axes
    ctx.strokeStyle = 'rgba(148, 163, 184, 0.28)';
    ctx.beginPath();
    const cx = Math.round(w / 2) + 0.5;
    const cy = Math.round(h / 2) + 0.5;
    ctx.moveTo(cx, 0);
    ctx.lineTo(cx, h);
    ctx.moveTo(0, cy);
    ctx.lineTo(w, cy);
    ctx.stroke();

    // Sub-ticks along center axes (5 ticks per division)
    const tickSize = 3 * dpr;
    ctx.beginPath();
    for (let i = 0; i <= H_DIVS * 5; i++) {
      const x = (w * i) / (H_DIVS * 5);
      ctx.moveTo(x, cy - tickSize);
      ctx.lineTo(x, cy + tickSize);
    }
    for (let j = 0; j <= V_DIVS * 5; j++) {
      const y = (h * j) / (V_DIVS * 5);
      ctx.moveTo(cx - tickSize, y);
      ctx.lineTo(cx + tickSize, y);
    }
    ctx.stroke();

    // Left Y-axis labels
    ctx.fillStyle = 'rgba(148, 163, 184, 0.65)';
    ctx.font = `${10 * dpr}px "SF Mono", Menlo, monospace`;
    ctx.textBaseline = 'middle';
    for (let j = 1; j < V_DIVS; j++) {
      const y = (h * j) / V_DIVS;
      const v = yToVoltage(y, h);
      const label = settings.unitMode === 'counts'
        ? `${Math.round(voltsToCounts(v))}`
        : `${v.toFixed(2)}V`;
      ctx.fillText(label, 6 * dpr, y - 6 * dpr);
    }
    ctx.restore();
  }

  function drawReferenceLine(volts, label, color, w, h, dpr) {
    const y = voltageToY(volts, h);
    if (y < 0 || y > h) return;
    ctx.save();
    ctx.strokeStyle = color;
    ctx.setLineDash([4 * dpr, 4 * dpr]);
    ctx.lineWidth = 1 * dpr;
    ctx.beginPath();
    ctx.moveTo(0, y);
    ctx.lineTo(w, y);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = color;
    ctx.font = `${10 * dpr}px "SF Mono", Menlo, monospace`;
    ctx.fillText(label, w - 34 * dpr, y - 6 * dpr);
    ctx.restore();
  }

  function drawTrace(samples, w, h, dpr, color, allowDots) {
    const len = samples.length;
    if (len === 0) return;

    const winLen = getWindowSampleCount();
    const denom = Math.max(1, winLen - 1);

    ctx.save();
    ctx.strokeStyle = color;
    ctx.fillStyle = color;
    ctx.lineWidth = 1.8 * dpr;
    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';

    const showVectors = settings.traceStyle === 'vectors' || settings.traceStyle === 'both';
    const showDots = allowDots && (settings.traceStyle === 'dots' || settings.traceStyle === 'both');

    if (showVectors) {
      ctx.beginPath();
      let started = false;
      for (let i = 0; i < len; i++) {
        const c = samples[i];
        if (Number.isNaN(c)) {
          started = false;
          continue;
        }
        const x = (i / denom) * w;
        const y = voltageToY(countsToVolts(c), h);
        if (!started) {
          ctx.moveTo(x, y);
          started = true;
        } else {
          ctx.lineTo(x, y);
        }
      }
      ctx.stroke();
    }

    if (showDots) {
      const r = Math.max(1.5 * dpr, Math.min(3 * dpr, w / (len * 3)));
      for (let i = 0; i < len; i++) {
        const c = samples[i];
        if (Number.isNaN(c)) continue;
        const x = (i / denom) * w;
        const y = voltageToY(countsToVolts(c), h);
        ctx.beginPath();
        ctx.arc(x, y, r, 0, Math.PI * 2);
        ctx.fill();
      }
    }
    ctx.restore();
  }

  function drawTriggerMarkers(w, h, dpr) {
    const trigY = voltageToY(settings.trigLevelV, h);
    const trigX = settings.horizPos * w;

    ctx.save();
    // Vertical trigger position marker
    ctx.strokeStyle = 'rgba(245, 158, 11, 0.35)';
    ctx.setLineDash([3 * dpr, 5 * dpr]);
    ctx.lineWidth = 1 * dpr;
    ctx.beginPath();
    ctx.moveTo(trigX, 0);
    ctx.lineTo(trigX, h);
    ctx.stroke();

    // Horizontal trigger level line
    if (trigY >= 0 && trigY <= h) {
      ctx.strokeStyle = 'rgba(245, 158, 11, 0.65)';
      ctx.setLineDash([6 * dpr, 4 * dpr]);
      ctx.beginPath();
      ctx.moveTo(0, trigY);
      ctx.lineTo(w, trigY);
      ctx.stroke();
      ctx.setLineDash([]);

      // Trigger arrow on right edge
      ctx.fillStyle = '#f59e0b';
      ctx.beginPath();
      ctx.moveTo(w - 12 * dpr, trigY);
      ctx.lineTo(w - 2 * dpr, trigY - 5 * dpr);
      ctx.lineTo(w - 2 * dpr, trigY + 5 * dpr);
      ctx.closePath();
      ctx.fill();
    }

    // Top trigger time marker
    ctx.fillStyle = '#f59e0b';
    ctx.beginPath();
    ctx.moveTo(trigX, 10 * dpr);
    ctx.lineTo(trigX - 5 * dpr, 2 * dpr);
    ctx.lineTo(trigX + 5 * dpr, 2 * dpr);
    ctx.closePath();
    ctx.fill();

    ctx.restore();
  }

  function drawCursors(w, h, dpr) {
    const x1 = cursors.t1 * w;
    const x2 = cursors.t2 * w;
    const y1 = cursors.v1 * h;
    const y2 = cursors.v2 * h;

    ctx.save();
    ctx.lineWidth = 1.2 * dpr;
    ctx.setLineDash([4 * dpr, 3 * dpr]);

    // Time cursors (magenta)
    ctx.strokeStyle = 'rgba(232, 121, 249, 0.85)';
    ctx.beginPath();
    ctx.moveTo(x1, 0);
    ctx.lineTo(x1, h);
    ctx.moveTo(x2, 0);
    ctx.lineTo(x2, h);
    ctx.stroke();

    // Voltage cursors (emerald)
    ctx.strokeStyle = 'rgba(52, 211, 153, 0.85)';
    ctx.beginPath();
    ctx.moveTo(0, y1);
    ctx.lineTo(w, y1);
    ctx.moveTo(0, y2);
    ctx.lineTo(w, y2);
    ctx.stroke();

    ctx.setLineDash([]);
    ctx.font = `bold ${10 * dpr}px "SF Mono", Menlo, monospace`;
    ctx.fillStyle = '#f0abfc';
    ctx.fillText('T1', x1 + 4 * dpr, 38 * dpr);
    ctx.fillText('T2', x2 + 4 * dpr, 38 * dpr);
    ctx.fillStyle = '#6ee7b7';
    ctx.fillText('V1', 46 * dpr, y1 - 6 * dpr);
    ctx.fillText('V2', 46 * dpr, y2 - 6 * dpr);
    ctx.restore();

    const totalMs = settings.timeDivMs * H_DIVS;
    const tA = (cursors.t1 - settings.horizPos) * totalMs;
    const tB = (cursors.t2 - settings.horizPos) * totalMs;
    const dtMs = Math.abs(tB - tA);
    const invDt = dtMs > 0.001 ? `${(1000 / dtMs).toFixed(1)} Hz` : '--';

    const vA = yToVoltage(y1, h);
    const vB = yToVoltage(y2, h);
    const dv = Math.abs(vB - vA);

    el.cursorReadout.innerHTML =
      `T1: ${tA.toFixed(1)} ms · T2: ${tB.toFixed(1)} ms · Period (Δt): <strong>${dtMs.toFixed(2)} ms</strong> (${invDt})<br>` +
      `V1: ${formatVoltOrCount(vA)} · V2: ${formatVoltOrCount(vB)} · ΔV: <strong>${formatVoltOrCount(dv)}</strong>` +
      ` <span style="opacity:0.7">· click to place ${cursors.nextPlace.toUpperCase()} or drag lines</span>`;
    el.cursorReadout.classList.remove('hidden');
  }

  // --- Canvas Pointer Interaction (Cursors & Trigger Drag) ---
  function getCanvasNormPos(evt) {
    const rect = el.canvas.getBoundingClientRect();
    return {
      nx: Math.max(0, Math.min(1, (evt.clientX - rect.left) / rect.width)),
      ny: Math.max(0, Math.min(1, (evt.clientY - rect.top) / rect.height)),
      rect,
    };
  }

  function findHitCursor(nx, ny, rect, trigNy) {
    if (settings.cursors) {
      const candidates = [
        { key: 't1', dist: Math.abs(nx - cursors.t1) * rect.width },
        { key: 't2', dist: Math.abs(nx - cursors.t2) * rect.width },
        { key: 'v1', dist: Math.abs(ny - cursors.v1) * rect.height },
        { key: 'v2', dist: Math.abs(ny - cursors.v2) * rect.height },
      ].sort((a, b) => a.dist - b.dist);
      if (candidates[0].dist < 18) {
        return candidates[0].key;
      }
    }
    if (settings.trigMode !== 'roll' && ((!settings.cursors && Math.abs(ny - trigNy) * rect.height < 14) || nx > 0.94)) {
      return 'trig';
    }
    return null;
  }

  el.canvas.addEventListener('pointerdown', (evt) => {
    const { nx, ny, rect } = getCanvasNormPos(evt);
    const h = el.canvas.height;
    const trigNy = voltageToY(settings.trigLevelV, h) / h;

    const hit = findHitCursor(nx, ny, rect, trigNy);
    if (hit) {
      cursors.dragging = hit;
      el.canvas.setPointerCapture(evt.pointerId);
      if (hit === 'trig') updateTriggerFromNy(ny);
      return;
    }

    // When Cursors are enabled, clicking anywhere places T1 / T2 alternately to measure period
    if (settings.cursors) {
      cursors[cursors.nextPlace] = nx;
      cursors.dragging = cursors.nextPlace;
      cursors.nextPlace = cursors.nextPlace === 't1' ? 't2' : 't1';
      el.canvas.setPointerCapture(evt.pointerId);
    }
  });

  el.canvas.addEventListener('pointermove', (evt) => {
    const { nx, ny, rect } = getCanvasNormPos(evt);
    if (!cursors.dragging) {
      const h = el.canvas.height || 400;
      const trigNy = voltageToY(settings.trigLevelV, h) / h;
      const hit = findHitCursor(nx, ny, rect, trigNy);
      if (hit === 't1' || hit === 't2') el.canvas.style.cursor = 'ew-resize';
      else if (hit === 'v1' || hit === 'v2' || hit === 'trig') el.canvas.style.cursor = 'ns-resize';
      else el.canvas.style.cursor = 'crosshair';
      return;
    }
    if (cursors.dragging === 't1') cursors.t1 = nx;
    else if (cursors.dragging === 't2') cursors.t2 = nx;
    else if (cursors.dragging === 'v1') cursors.v1 = ny;
    else if (cursors.dragging === 'v2') cursors.v2 = ny;
    else if (cursors.dragging === 'trig') updateTriggerFromNy(ny);
  });

  el.canvas.addEventListener('pointerup', (evt) => {
    if (cursors.dragging) {
      cursors.dragging = null;
      try {
        el.canvas.releasePointerCapture(evt.pointerId);
      } catch (_) {}
    }
  });

  function updateTriggerFromNy(ny) {
    const h = el.canvas.height || 400;
    const v = Math.max(0, Math.min(settings.vref, yToVoltage(ny * h, h)));
    settings.trigLevelV = v;
    el.trigLevel.value = v.toFixed(2);
    updateBadges();
  }

  // --- Web Serial Reader ---
  async function connectSerial() {
    if (serialPort) {
      await disconnectSerial();
      return;
    }

    stopDemo();

    try {
      const port = await navigator.serial.requestPort();
      const baudRate = parseInt(el.baudSelect.value, 10) || 115200;
      await port.open({
        baudRate,
        dataBits: 8,
        stopBits: 1,
        parity: 'none',
        bufferSize: 16384,
      });

      serialPort = port;
      serialClosing = false;
      skipFirstSerialLine = true;
      sourceMode = 'serial';
      clearBuffer();
      setRunning(true);

      el.btnConnect.textContent = 'Disconnect';
      el.btnConnect.classList.add('disconnect');
      el.statusDot.className = 'brand-dot connected';
      el.statPort.textContent = `${baudRate} 8N1`;
      el.btnRunStop.disabled = false;

      readSerialLoop(port);
    } catch (err) {
      if (err && err.name !== 'NotFoundError') {
        appendConsole(`[Serial Error] ${err.message}`);
        alert(`Could not open serial port: ${err.message}`);
      }
      await disconnectSerial();
    }
  }

  async function readSerialLoop(port) {
    const decoder = new TextDecoder();
    let carry = '';

    while (port.readable && !serialClosing) {
      serialReader = port.readable.getReader();
      try {
        while (true) {
          const { value, done } = await serialReader.read();
          if (done) break;
          if (!value) continue;

          carry += decoder.decode(value, { stream: true });
          const lines = carry.split(/\r?\n/);
          carry = lines.pop() || '';

          for (let i = 0; i < lines.length; i++) {
            const trimmed = lines[i].trim();
            if (!trimmed) continue;
            if (skipFirstSerialLine) {
              skipFirstSerialLine = false;
              continue; // Discard potentially truncated fragment at stream attach
            }
            if (/^\d{1,4}$/.test(trimmed)) {
              const sample = parseInt(trimmed, 10);
              if (sample >= 0 && sample <= ADC_MAX_COUNTS) {
                pushSample(sample, trimmed);
              } else {
                droppedLines++;
              }
            } else {
              droppedLines++;
              if (consoleVisible) appendConsole(`[skip] ${trimmed}`);
            }
          }
        }
      } catch (err) {
        if (!serialClosing) {
          appendConsole(`[Read Error] ${err.message}`);
        }
      } finally {
        try {
          serialReader.releaseLock();
        } catch (_) {}
        serialReader = null;
      }
      break;
    }

    if (!serialClosing) {
      await disconnectSerial();
    }
  }

  async function disconnectSerial() {
    serialClosing = true;
    try {
      if (serialReader) {
        await serialReader.cancel();
      }
    } catch (_) {}
    try {
      if (serialPort) {
        await serialPort.close();
      }
    } catch (_) {}

    serialPort = null;
    serialReader = null;
    if (sourceMode === 'serial') {
      sourceMode = 'none';
      setRunning(false);
    }

    el.btnConnect.textContent = 'Connect Serial';
    el.btnConnect.classList.remove('disconnect');
    if (sourceMode === 'none') {
      el.statusDot.className = 'brand-dot';
      el.statPort.textContent = 'None';
      el.btnRunStop.disabled = true;
      setStateBadge('IDLE', '');
    }
  }

  // --- Demo Signal Generator (simulates UART1 12-bit ADC stream) ---
  function toggleDemo() {
    if (sourceMode === 'demo') {
      stopDemo();
    } else {
      startDemo();
    }
  }

  async function startDemo() {
    if (serialPort) {
      await disconnectSerial();
    }
    clearBuffer();
    sourceMode = 'demo';
    demoPhase = 0;
    setRunning(true);

    el.btnDemo.classList.add('active');
    el.btnDemo.textContent = 'Stop Demo';
    el.statusDot.className = 'brand-dot demo';
    el.statPort.textContent = 'Demo Simulator';
    el.btnRunStop.disabled = false;

    const tickMs = 20;
    demoTimer = setInterval(() => {
      if (!running) return;
      const fs = settings.sampleRateHz;
      const batchCount = Math.max(1, Math.round((fs * tickMs) / 1000));
      const shape = el.demoWave.value;
      const freq = Math.max(1, parseFloat(el.demoFreq.value) || 50);
      const ampV = Math.max(0.05, Math.min(settings.vref, parseFloat(el.demoAmp.value) || 2.6));
      const noiseCounts = parseFloat(el.demoNoise.value) || 0;
      const midV = settings.vref * 0.5;
      const phaseInc = (2 * Math.PI * freq) / fs;

      for (let i = 0; i < batchCount; i++) {
        const t = (demoPhase / (2 * Math.PI)) % 1;
        let v = midV;

        if (shape === 'sine') {
          v = midV + (ampV * 0.5) * Math.sin(demoPhase);
        } else if (shape === 'square') {
          v = t < 0.5 ? midV + ampV * 0.5 : midV - ampV * 0.5;
        } else if (shape === 'pwm25') {
          v = t < 0.25 ? midV + ampV * 0.5 : midV - ampV * 0.5;
        } else if (shape === 'triangle') {
          const tri = t < 0.5 ? 4 * t - 1 : 3 - 4 * t;
          v = midV + (ampV * 0.5) * tri;
        } else if (shape === 'sawtooth') {
          v = midV + (ampV * 0.5) * (2 * t - 1);
        }

        const noise = (Math.random() - 0.5) * noiseCounts;
        const counts = Math.round(voltsToCounts(v) + noise);
        pushSample(counts, i === 0 ? `${Math.max(0, Math.min(4095, counts))}` : undefined);
        demoPhase += phaseInc;
        if (demoPhase > Math.PI * 2000) demoPhase %= Math.PI * 2;
      }
    }, tickMs);
  }

  function stopDemo() {
    if (demoTimer) {
      clearInterval(demoTimer);
      demoTimer = null;
    }
    if (sourceMode === 'demo') {
      sourceMode = 'none';
      setRunning(false);
      el.statusDot.className = 'brand-dot';
      el.statPort.textContent = 'None';
      el.btnRunStop.disabled = true;
      setStateBadge('IDLE', '');
    }
    el.btnDemo.classList.remove('active');
    el.btnDemo.textContent = 'Demo Signal';
  }

  // --- UI State & Control Sync ---
  function setRunning(isRunning) {
    running = isRunning;
    el.btnRunStop.textContent = running ? 'Freeze' : (sourceMode === 'none' ? 'Freeze' : 'Resume');
    el.btnRunStop.classList.toggle('stopped', !running && sourceMode !== 'none');
    if (!running && sourceMode !== 'none') {
      setStateBadge('FROZEN', 'stopped');
    }
  }

  function setCursorsEnabled(enabled) {
    settings.cursors = Boolean(enabled);
    el.chkCursors.checked = settings.cursors;
    el.btnCursors.classList.toggle('active', settings.cursors);
    el.btnCursors.textContent = settings.cursors ? 'Cursors ON' : 'Cursors';
  }

  function setStateBadge(text, cls) {
    el.badgeState.textContent = text;
    el.badgeState.className = 'pill pill-state' + (cls ? ` ${cls}` : '');
  }

  function updateBadges() {
    el.badgeTimebase.textContent = `${settings.timeDivMs} ms/div`;
    el.badgeVdiv.textContent = settings.unitMode === 'counts'
      ? `${Math.round(voltsToCounts(settings.vDiv))} cnt/div`
      : `${settings.vDiv.toFixed(2)} V/div`;

    const arrow = settings.trigEdge === 'rising' ? '↑' : '↓';
    const trigStr = formatVoltOrCount(settings.trigLevelV);
    el.badgeTrig.textContent = settings.trigMode === 'roll'
      ? 'MODE: ROLL (LIVE)'
      : `TRIG: ${settings.trigMode.toUpperCase()} ${arrow} ${trigStr}`;
    el.trigLevelLabel.textContent = trigStr;
  }

  function updateStatsUI() {
    el.statSamples.textContent = totalSamples.toLocaleString();
    el.statDropped.textContent = droppedLines.toLocaleString();
    el.statLatest.textContent = latestRaw === null
      ? '--'
      : `${latestRaw} (${countsToVolts(latestRaw).toFixed(2)} V)`;
    el.measRate.textContent = `${measuredRate} S/s`;

    if (consoleVisible && consoleLines.length > 0) {
      const prevBottom = el.serialConsole.scrollHeight - el.serialConsole.clientHeight - el.serialConsole.scrollTop < 24;
      el.serialConsole.textContent = consoleLines.join('\n');
      if (prevBottom) {
        el.serialConsole.scrollTop = el.serialConsole.scrollHeight;
      }
    }
  }

  function autoFitVertical() {
    if (displaySamples.length < 2) return;
    let minC = Infinity;
    let maxC = -Infinity;
    for (let i = 0; i < displaySamples.length; i++) {
      const c = displaySamples[i];
      if (Number.isNaN(c)) continue;
      if (c < minC) minC = c;
      if (c > maxC) maxC = c;
    }
    if (!Number.isFinite(minC)) return;

    const minV = countsToVolts(minC);
    const maxV = countsToVolts(maxC);
    const span = Math.max(0.1, (maxV - minV) * 1.25);
    const rawVdiv = span / V_DIVS;
    const options = [0.1, 0.2, 0.5, 1.0, 2.0];
    const chosen = options.find((opt) => opt >= rawVdiv) || 2.0;

    settings.vDiv = chosen;
    settings.vOffset = -((minV + maxV) * 0.5);
    el.vDiv.value = String(chosen);
    el.vOffset.value = settings.vOffset.toFixed(2);
    updateBadges();
  }

  function resetVerticalFullScale() {
    settings.vDiv = 0.5;
    settings.vOffset = -(settings.vref * 0.5);
    el.vDiv.value = '0.5';
    el.vOffset.value = settings.vOffset.toFixed(2);
    updateBadges();
  }

  // --- Export CSV & PNG ---
  function exportCsv() {
    if (displaySamples.length === 0) {
      alert('No waveform samples captured yet.');
      return;
    }
    const dtMs = 1000 / settings.sampleRateHz;
    const rows = ['index,time_ms,adc_raw,voltage_v'];
    for (let i = 0; i < displaySamples.length; i++) {
      const c = displaySamples[i];
      if (Number.isNaN(c)) continue;
      const tMs = (i * dtMs).toFixed(4);
      const v = countsToVolts(c).toFixed(5);
      rows.push(`${i},${tMs},${Math.round(c)},${v}`);
    }
    const blob = new Blob([rows.join('\n') + '\n'], { type: 'text/csv;charset=utf-8' });
    triggerDownload(URL.createObjectURL(blob), `nuc140_scope_${Date.now()}.csv`);
  }

  function exportPng() {
    const url = el.canvas.toDataURL('image/png');
    triggerDownload(url, `nuc140_scope_${Date.now()}.png`);
  }

  function triggerDownload(url, filename) {
    const a = document.createElement('a');
    a.href = url;
    a.download = filename;
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    if (url.startsWith('blob:')) {
      setTimeout(() => URL.revokeObjectURL(url), 1000);
    }
  }

  // --- Event Listeners ---
  el.btnConnect.addEventListener('click', connectSerial);
  el.btnDemo.addEventListener('click', toggleDemo);
  el.btnRunStop.addEventListener('click', () => {
    setRunning(!running);
  });
  el.btnCursors.addEventListener('click', () => {
    setCursorsEnabled(!settings.cursors);
  });
  el.btnClear.addEventListener('click', clearBuffer);
  el.btnExportCsv.addEventListener('click', exportCsv);
  el.btnExportPng.addEventListener('click', exportPng);
  el.btnMinimize.addEventListener('click', () => setViewMode('minimized'));
  el.btnMaximize.addEventListener('click', () => setViewMode('maximized'));
  el.btnRestoreFloat.addEventListener('click', () => setViewMode('normal'));

  window.addEventListener('keydown', (evt) => {
    const tag = evt.target && evt.target.tagName;
    if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return;
    if (evt.code === 'Space' && !el.btnRunStop.disabled) {
      evt.preventDefault();
      setRunning(!running);
    } else if (evt.key === 'c' || evt.key === 'C') {
      setCursorsEnabled(!settings.cursors);
    } else if (evt.key === 'Escape' && viewMode !== 'normal') {
      setViewMode('normal');
    } else if (evt.key === 'f' || evt.key === 'F') {
      setViewMode('maximized');
    } else if (evt.key === 'm' || evt.key === 'M') {
      setViewMode('minimized');
    }
  });

  el.btnToggleConsole.addEventListener('click', () => {
    consoleVisible = !consoleVisible;
    el.serialConsole.classList.toggle('hidden', !consoleVisible);
    el.btnToggleConsole.textContent = consoleVisible ? 'Hide Raw UART' : 'Show Raw UART';
  });

  el.timeDiv.addEventListener('change', () => {
    settings.timeDivMs = parseFloat(el.timeDiv.value) || 20;
    lastTriggerSampleSeq = 0;
    displayTriggered = false;
    updateBadges();
  });

  el.sampleRate.addEventListener('change', () => {
    settings.sampleRateHz = Math.max(10, parseFloat(el.sampleRate.value) || 1000);
    lastTriggerSampleSeq = 0;
    displayTriggered = false;
    updateBadges();
  });

  el.horizPos.addEventListener('input', () => {
    settings.horizPos = parseFloat(el.horizPos.value) || 0.25;
  });

  el.vDiv.addEventListener('change', () => {
    settings.vDiv = parseFloat(el.vDiv.value) || 0.5;
    updateBadges();
  });

  el.vOffset.addEventListener('input', () => {
    settings.vOffset = parseFloat(el.vOffset.value) || 0;
  });

  el.vref.addEventListener('change', () => {
    settings.vref = Math.max(1.0, Math.min(5.5, parseFloat(el.vref.value) || 3.3));
    el.trigLevel.max = settings.vref.toFixed(2);
    el.vOffset.min = (-settings.vref).toFixed(2);
    el.vOffset.max = settings.vref.toFixed(2);
    settings.trigLevelV = Math.min(settings.trigLevelV, settings.vref);
    el.trigLevel.value = settings.trigLevelV.toFixed(2);
    updateBadges();
  });

  el.unitMode.addEventListener('change', () => {
    settings.unitMode = el.unitMode.value;
    updateBadges();
  });

  el.btnFit.addEventListener('click', autoFitVertical);
  el.btnResetV.addEventListener('click', resetVerticalFullScale);

  el.trigMode.addEventListener('change', () => {
    settings.trigMode = el.trigMode.value;
    updateBadges();
  });

  el.trigEdge.addEventListener('change', () => {
    settings.trigEdge = el.trigEdge.value;
    updateBadges();
  });

  el.trigLevel.addEventListener('input', () => {
    settings.trigLevelV = parseFloat(el.trigLevel.value) || 0;
    updateBadges();
  });

  el.btnTrig50.addEventListener('click', () => {
    if (displaySamples.length > 0) {
      let minC = Infinity;
      let maxC = -Infinity;
      for (let i = 0; i < displaySamples.length; i++) {
        const c = displaySamples[i];
        if (Number.isNaN(c)) continue;
        if (c < minC) minC = c;
        if (c > maxC) maxC = c;
      }
      if (Number.isFinite(minC)) {
        settings.trigLevelV = countsToVolts((minC + maxC) * 0.5);
      } else {
        settings.trigLevelV = settings.vref * 0.5;
      }
    } else {
      settings.trigLevelV = settings.vref * 0.5;
    }
    el.trigLevel.value = settings.trigLevelV.toFixed(2);
    updateBadges();
  });

  el.traceStyle.addEventListener('change', () => {
    settings.traceStyle = el.traceStyle.value;
  });

  el.chkPersist.addEventListener('change', () => {
    settings.persist = el.chkPersist.checked;
    if (!settings.persist) persistHistory = [];
  });

  el.chkCursors.addEventListener('change', () => {
    setCursorsEnabled(el.chkCursors.checked);
  });

  // Handle physical USB-UART unplug
  if ('serial' in navigator) {
    navigator.serial.addEventListener('disconnect', (evt) => {
      if (serialPort && evt.target === serialPort) {
        appendConsole('[Serial] Device disconnected.');
        disconnectSerial();
      }
    });
  }

  // --- Main Render & Measurement Loop ---
  let lastMeasTime = 0;
  function frameLoop(now) {
    acquireDisplayFrame();
    renderScope();

    if (now - rateLastTime >= 500) {
      measuredRate = Math.round((rateWindowSamples * 1000) / (now - rateLastTime));
      rateWindowSamples = 0;
      rateLastTime = now;
    }

    if (now - lastMeasTime >= 150) {
      computeMeasurements(displaySamples);
      updateStatsUI();
      lastMeasTime = now;
    }

    requestAnimationFrame(frameLoop);
  }

  // Init
  checkCompatibility();
  updateBadges();
  window.addEventListener('resize', renderScope);
  requestAnimationFrame(frameLoop);
})();
