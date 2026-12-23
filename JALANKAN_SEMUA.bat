@echo off
title Smart Pet Care IoT - Launcher (Tanpa Docker)
echo ==================================================
echo   SMART PET CARE IoT - LOCAL STACK LAUNCHER
echo ==================================================
echo.

set PATH=D:\IOT\tools\node\node-v22.24.0-win-x64;%PATH%

echo [1/5] Menyalakan MQTT Broker (Port 1883)...
start "1. MQTT Broker (1883)" cmd /k "cd /d D:\IOT\tools\nodered_app && D:\IOT\tools\node\node-v22.24.0-win-x64\node.exe D:\IOT\tools\mqtt_broker.js"

echo [2/5] Menyalakan InfluxDB (Port 8086)...
start "2. InfluxDB (8086)" cmd /k "cd /d D:\IOT\tools\influxdb && influxd.exe --bolt-path D:\IOT\tools\influx_data\influxd.bolt --engine-path D:\IOT\tools\influx_data\engine"

timeout /t 4 /nobreak >nul

echo [3/5] Menyalakan Node-RED (Port 1880)...
start "3. Node-RED (1880)" cmd /k "cd /d D:\IOT\tools\nodered_app && D:\IOT\tools\node\node-v22.24.0-win-x64\node.exe node_modules\node-red\red.js -u D:\IOT\tools\nodered_data"

echo [4/5] Menyalakan Grafana (Port 3000)...
start "4. Grafana (3000)" cmd /k "cd /d D:\IOT\tools\grafana\grafana-v11.5.2\bin && grafana-server.exe"

timeout /t 4 /nobreak >nul

echo [5/5] Menyalakan Simulator ESP32 + Kucing Virtual...
start "5. Simulator Kucing Virtual" cmd /k "cd /d D:\IOT\implementasi && python virtual_esp32_cat.py"

echo.
echo Semua layanan sudah dijalankan!
echo   - Node-RED : http://localhost:1880
echo   - InfluxDB : http://localhost:8086
echo   - Grafana  : http://localhost:3000  (admin / smartpetcare123)
echo.
pause
