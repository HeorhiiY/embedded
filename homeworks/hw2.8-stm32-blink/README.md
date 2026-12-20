# STM32 blink LED

In this project I flashed the board without the ST-LINK, over USB (DFU bootloader), with the following command:

```bash
~/.local/share/stm32cube/bundles/programmer/2.24.0+st.1/bin/STM32_Programmer_CLI \
    -c port=USB1 \
    -w build/Release/hw2.8-stm32-blink.elf \
    -v \
    -g 0x08000000
```

Output:

```text
      -------------------------------------------------------------------
                        STM32CubeProgrammer v2.24.0
      -------------------------------------------------------------------

USB speed   : Full Speed (12MBit/s)
Manuf. ID   : STMicroelectronics
Product ID  : STM32  BOOTLOADER
SN          : 33A736773132
DFU protocol: 1.1
Board       : --
Device ID   : 0x431
Device name : STM32F411xC/E
Warning: Could not read NVM size at address 0x1FFF7A22; using the default size.
NVM size    : 512 KBytes (default)
Warning: Available NVM size can be less than displayed value depending on part number
Device type : MCU
Revision ID : --
Device CPU  : Cortex-M4

Opening and parsing file: hw2.8-stm32-blink.elf

Memory Programming ...
  File          : hw2.8-stm32-blink.elf
  Size          : 3.996 KB (4092 B)
  Address       : 0x08000000

Erasing memory corresponding to segment 0:
Erasing internal memory sector 0
Download in Progress:
[==================================================] 100%

File download complete
Time elapsed during download operation: 00:00:00.406

Verifying...

File size < 32KB legacy verify will be used
Read progress:
[==================================================] 100%

Time elapsed during verifying operation: 00:00:00.007

Download verified successfully

RUNNING Program ...
  Address:      : 0x8000000
Start operation achieved successfully
```

## Setup

![setup](docu/setup.jpg)

## Demo



https://github.com/user-attachments/assets/bc4c942f-903c-45de-b67d-c6c2a08352f5

