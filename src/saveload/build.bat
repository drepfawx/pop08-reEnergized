@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /LD /O2 /EHa /MT /Zi saveload.cpp /Fesaveload.dll /link /MAP:saveload.map /OPT:NOICF || exit /b 1
copy /y saveload.dll "D:\SteamLibrary\steamapps\common\Prince of Persia\saveload.dll" || exit /b 1
echo BUILT AND COPIED
