@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /LD /O2 /EHa /MT /Zi dllmain.cpp dlc_classes_data.cpp /Fedinput8.dll /link /DEF:dinput8.def user32.lib /MAP:dinput8.map /OPT:NOICF || exit /b 1
copy /y dinput8.dll "D:\SteamLibrary\steamapps\common\Prince of Persia\dinput8.dll"
del "D:\SteamLibrary\steamapps\common\Prince of Persia\dlc_dll_log.txt" 2>nul
echo DEPLOYED
