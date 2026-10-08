@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /LD /O2 /EHa /MT /Zi energize.cpp /Feenergize.dll /link /MAP:energize.map /OPT:NOICF || exit /b 1
copy /y energize.dll "D:\SteamLibrary\steamapps\common\Prince of Persia\energize.dll" || exit /b 1
echo BUILT AND COPIED
