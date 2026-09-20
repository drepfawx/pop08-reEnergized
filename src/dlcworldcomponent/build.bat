@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /LD /O2 /EHa /MT /Zi dlcworldcomponent.cpp /Fedlcworldcomponent.dll /link /MAP:dlcworldcomponent.map /OPT:NOICF || exit /b 1
copy /y dlcworldcomponent.dll "D:\SteamLibrary\steamapps\common\Prince of Persia\dlcworldcomponent.dll" || exit /b 1
echo BUILT AND COPIED
