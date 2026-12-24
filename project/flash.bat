@echo off
rem Flash build\smallai_f103.bin through ST-Link (SWD) and reset.
setlocal
set "PROJ=%~dp0"
set "PGM=C:\Users\leyi\AppData\Local\stm32cube\bundles\programmer\2.24.0+st.1\bin\STM32_Programmer_CLI.exe"

if not exist "%PROJ%build\smallai_f103.bin" (
    echo [ERROR] build\smallai_f103.bin not found. Run build.bat first.
    exit /b 1
)

"%PGM%" -c port=SWD -w "%PROJ%build\smallai_f103.bin" 0x08000000 -v -rst
