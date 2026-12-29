#include "NUC100Series.h"
#include "system_NUC100Series.h"

void SYS_Clock_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frequency External Crystal
    CLK -> PWRCON |= (0x01UL << 0);
    
    //Wait till Clock is Stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL Clock to 48 MHz
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till the clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select PLL Clock as Core Clock
    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configures PC.12 as GPIO_Pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //Configures PC.12 as Push Pull Output Mode
    PC -> PMD = (PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);

    //Configure GPIO pin as Low
    PC -> DOUT &= ~(0x01UL << 12);

    SYS -> REGWRPROT = 0x00;

}

void UART1_Init()
{
    //Unlock System registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable the UART1 Gate Clock
    CLK -> APBCLK |= (0x01UL << 17);

    //Select PLL as UART1 Clock Source
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x03UL << 24)) | (0x01UL << 24);

    //Set Clock Divider as 1
    CLK -> CLKDIV &= ~(0x0FUL << 8);

    //Multiplex PB.4 (UART1_RXD) and PB.5 (UART1_TXD)
    SYS -> GPB_MFP |= (0x03UL << 4);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;

    //Reset the TX and RX FIFO Buffers
    UART1 ->FCR = (0x03UL << 1);

    //Configure LCR as 1 start + 8 data + 1 stop
    UART1 -> LCR = (0x03UL << 0);

    //configure Baud Rate as 115200
    UART1 -> BAUD = 24UL;
}

void UART1_SendChar(uint8_t ch)
{
    while(UART1 -> FSR & (0x01UL << 23));
    UART1 -> THR = ch;
}

void UART1_SendString(const char *str)
{
    while(*str != '\0')
    {
        UART1_SendChar((uint8_t)*str);
        str ++;
    }
}

void UART1_SendUInt(uint32_t val)
{
    char buf[12];
    uint8_t idx = 11;
    buf[idx] = '\0';
    if(val == 0)
    {
        UART1_SendChar('0');
        return;
    }
    else
    {
        while(val > 0 && idx > 0)
        {
            idx --;
            buf[idx] = (char)('0' + val % 10UL);
            val = val / 10UL;
        }
    }
    UART1_SendString(&buf[idx]);
}


int main()
{

    SYS_Clock_Init();
    GPIO_Init();
    UART1_Init();
    UART1_SendString("Chunk 6.1 boot\r\n");
    while(1)
    {
        
    }
}