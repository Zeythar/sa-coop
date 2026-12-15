@echo off
rem SA:COOP Hard Mode edition: gets the latest version from github.com/Zeythar/sa-coop. Close the game first.
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0coop\update-coop.ps1"
pause
