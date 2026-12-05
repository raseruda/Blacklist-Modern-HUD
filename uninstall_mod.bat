@echo off
setlocal
set "GAME_SYS=C:\Program Files (x86)\Steam\steamapps\common\Tom Clancy's Splinter Cell Blacklist\src\SYSTEM"

if exist "%GAME_SYS%\version.dll" del /F /Q "%GAME_SYS%\version.dll"
if exist "%GAME_SYS%\BlacklistModernHUD.ini" del /F /Q "%GAME_SYS%\BlacklistModernHUD.ini"
if exist "%GAME_SYS%\BlacklistModernHUD.log" del /F /Q "%GAME_SYS%\BlacklistModernHUD.log"
if exist "%GAME_SYS%\BlacklistModernHUD" rmdir /S /Q "%GAME_SYS%\BlacklistModernHUD"
if exist "%GAME_SYS%\_BACKUP_ORIGINAL\Blacklist.ini" copy /Y "%GAME_SYS%\_BACKUP_ORIGINAL\Blacklist.ini" "%GAME_SYS%\Blacklist.ini" >nul

echo Mod removido. Arquivos originais restaurados a partir de _BACKUP_ORIGINAL.
pause
