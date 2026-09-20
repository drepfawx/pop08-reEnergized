@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /LD /O2 /EHa /MT /Zi shapeshift.cpp /Feshapeshift.dll /link /MAP:shapeshift.map /OPT:NOICF || exit /b 1
copy /y shapeshift.dll "D:\SteamLibrary\steamapps\common\Prince of Persia\shapeshift.dll" || exit /b 1
echo BUILT AND COPIED
