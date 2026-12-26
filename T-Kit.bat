@echo off
title T-Kit
cd /d "%~dp0"
set "UV=%USERPROFILE%\.local\bin\uv.exe"
if not exist "%UV%" for /f "delims=" %%i in ('where uv 2^>nul') do set "UV=%%i"
if not exist "%UV%" (
  echo T-Kit needs uv, a small program that fetches Python for it.
  echo Install it with:   winget install --id astral-sh.uv
  echo Then start T-Kit again.
  pause
  exit /b 1
)
"%UV%" run --quiet --script pc\tkit.py %*
if errorlevel 1 pause
