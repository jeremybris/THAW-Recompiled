@echo off
rem Starts the port. Extra arguments go to the game, e.g. run.bat --log.level=debug
if not exist "%~dp0out\build\win-amd64\Release\thaw.exe" call "%~dp0tools\build.bat" Release || exit /b 1
start "" /d "%~dp0out\build\win-amd64\Release" thaw.exe --game_data_root="%~dp0game" %*
