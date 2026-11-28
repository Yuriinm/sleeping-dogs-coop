@echo off
rem Teste do coop sozinho: no jogo, abra o console (F8) e digite: host
rem Depois rode este arquivo. O fantoche vai repetir voce, vindo pela rede, 1,5 m ao lado.
rem Para simular internet ruim, troque os numeros: atraso em ms e perda em %.
cd /d "%~dp0build"
netprobe.exe 127.0.0.1 7777 0 eco 100 5
pause
