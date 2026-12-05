@echo off
setlocal
set "GAME_SYS=C:\Program Files (x86)\Steam\steamapps\common\Tom Clancy's Splinter Cell Blacklist\src\SYSTEM"
set "DIST=%~dp0dist"

if not exist "%GAME_SYS%\_BACKUP_ORIGINAL" mkdir "%GAME_SYS%\_BACKUP_ORIGINAL"
if not exist "%GAME_SYS%\_BACKUP_ORIGINAL\Blacklist.ini" copy "%GAME_SYS%\Blacklist.ini" "%GAME_SYS%\_BACKUP_ORIGINAL\Blacklist.ini" >nul

copy /Y "%DIST%\version.dll" "%GAME_SYS%\version.dll" >nul
if not exist "%GAME_SYS%\BlacklistModernHUD.ini" copy "%DIST%\BlacklistModernHUD.ini" "%GAME_SYS%\BlacklistModernHUD.ini" >nul
xcopy /E /I /Y "%DIST%\BlacklistModernHUD" "%GAME_SYS%\BlacklistModernHUD" >nul

echo Mod Blacklist Modern HUD instalado em: "%GAME_SYS%"
pause
