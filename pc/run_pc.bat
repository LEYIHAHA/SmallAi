@echo off
cd /d "%~dp0"
python pc_app.py
if errorlevel 1 pause
