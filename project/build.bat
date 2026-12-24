@echo off
rem Build the firmware with the STM32Cube bundled CMake + Ninja + arm-none-eabi-gcc.
setlocal
set "PROJ=%~dp0"
set "STC=C:\Users\leyi\AppData\Local\stm32cube\bundles"
set "PATH=%STC%\gnu-tools-for-stm32\15.3.1+st.1\bin;%STC%\cmake\4.4.3+st.1\bin;%STC%\ninja\1.13.2+st.1\bin;%PATH%"

cmake -S "%PROJ%." -B "%PROJ%build" -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
cmake --build "%PROJ%build"
