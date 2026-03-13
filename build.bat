@echo off
chcp 65001 > nul
echo Компиляция Esports Match Tracker...

set PG_DIR=C:\Program Files\PostgreSQL\17

gcc main.c ^
    -I"%PG_DIR%\include" ^
    -L"%PG_DIR%\lib" ^
    -lpq ^
    -o esports.exe

if %ERRORLEVEL% == 0 (
    echo.
    echo Успешно скомпилировано: esports.exe
) else (
    echo.
    echo Ошибка компиляции! Проверьте путь к PostgreSQL в переменной PG_DIR.
)
pause
