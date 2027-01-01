@echo off
setlocal
cd /d "%~dp0"
set "PYTHONUTF8=1"
set "TOOL=DSTV-Prepare-1.17.pyz"
if not exist "%TOOL%" set "TOOL=prepare.py"
if not exist "%TOOL%" (
    echo Please extract the whole ZIP first.
    pause
    exit /b 1
)
set "RUNPY=py -3"
where py >nul 2>nul
if errorlevel 1 set "RUNPY=python"
%RUNPY% -c "import sys;sys.exit(0 if sys.version_info >= (3,10) else 1)" >nul 2>nul
if errorlevel 1 (
    echo Install Python 3.10 or later from python.org. Python 3.12 recommended.
    pause
    exit /b 1
)
if exist ".dstv-venv\Scripts\python.exe" set "RUNPY=.dstv-venv\Scripts\python.exe"
%RUNPY% -c "import numpy; from PIL import Image" >nul 2>nul
if errorlevel 1 (
    echo First run: Pillow and NumPy are needed for the local conversion.
    choice /c YN /m "Install from PyPI in a .dstv-venv folder here"
    if errorlevel 2 exit /b 1
    if not exist ".dstv-venv\Scripts\python.exe" (
        %RUNPY% -m venv .dstv-venv
        if errorlevel 1 goto :failure
    )
    .dstv-venv\Scripts\python.exe -m pip install --only-binary=:all: -r requirements.txt
    if errorlevel 1 goto :failure
    set "RUNPY=.dstv-venv\Scripts\python.exe"
)
if "%~1"=="" (
    %RUNPY% "%TOOL%"
) else (
    %RUNPY% "%TOOL%" "%~f1"
)
if errorlevel 1 goto :failure
pause
exit /b 0
:failure
echo Setup failed. See README.md for manual commands.
pause
exit /b 1
