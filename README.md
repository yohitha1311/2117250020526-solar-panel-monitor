# Solar Panel Monitor (starter)

Java 17 + Spring Boot web dashboard. No SQL database; readings are saved to a CSV file.

## Import into Eclipse
1. Extract this ZIP.
2. In Eclipse: **File → Import → Maven → Existing Maven Projects**.
3. Select the extracted `SolarPanelMonitor` folder and finish.
4. Wait for Maven dependencies to download.
5. Open `src/main/java/com/skiya/solar/SolarPanelMonitorApplication.java`.
6. Right-click → **Run As → Java Application**.
7. Open `http://localhost:8080`.

## Test without hardware
Click **Add demo reading**. These values are simulated and must not be reported as real sensor data.

## ESP32 API (firmware will be added after wiring is verified)
POST JSON to `http://<computer-LAN-IP>:8080/api/solar/data`:
```json
{"voltage":12.4,"current":0.35,"lightLevel":8200}
```
ESP32 and laptop must be on the same Wi-Fi network.

## Endpoints
- GET `/api/solar/latest`
- GET `/api/solar/readings`
- POST `/api/solar/data`
- POST `/api/solar/demo`

## Docker
`docker build -t solar-panel-monitor .`
`docker run -p 8080:8080 -v solar-data:/app/data solar-panel-monitor`

The project is a starter dashboard. Hardware-specific ESP32 code and public cloud deployment will be completed after verifying the exact sensor models and safe wiring.
