package com.skiya.solar.service;

import com.skiya.solar.model.SolarReading;
import org.springframework.stereotype.Service;
import java.nio.file.*;
import java.util.*;

@Service
public class SolarDataService {
    private final List<SolarReading> readings = new ArrayList<>();
    private final Path csv = Paths.get("data", "solar-readings.csv");

    public SolarDataService() {
        try {
            if (Files.exists(csv)) {
                List<String> ls = Files.readAllLines(csv);
                for (int i = 1; i < ls.size(); i++) {
                    String[] p = ls.get(i).split(",", -1);
                    if (p.length >= 4) {
                        double v = Double.parseDouble(p[1]);
                        double c = Double.parseDouble(p[2]);
                        double l = Double.parseDouble(p[3]);
                        String status = (p.length > 4 && !p[4].isBlank()) ? p[4] : "MONITORING";
                        Double power = (p.length > 5) ? parseNullableDouble(p[5]) : null;
                        Double temp = (p.length > 6) ? parseNullableDouble(p[6]) : null;
                        Double hum = (p.length > 7) ? parseNullableDouble(p[7]) : null;
                        SolarReading r = new SolarReading(
                            v, c, power != null ? power : (v * c), l, temp, hum, status);
                        r.timestamp = java.time.Instant.parse(p[0]);
                        readings.add(r);
                    }
                }
            }
        } catch (Exception e) {
            System.err.println("CSV load: " + e.getMessage());
        }
        if (readings.isEmpty()) {
            readings.add(new SolarReading(0, 0, 0, "WAITING_FOR_SENSOR"));
        }
    }

    private static Double parseNullableDouble(String raw) {
        if (raw == null || raw.isBlank()) {
            return null;
        }
        return Double.parseDouble(raw.trim());
    }

    public synchronized List<SolarReading> all() {
        return new ArrayList<>(readings.subList(Math.max(0, readings.size() - 100), readings.size()));
    }

    public synchronized SolarReading latest() {
        return readings.get(readings.size() - 1);
    }

    public synchronized SolarReading add(double v, double c, double l) {
        return add(v, c, null, l, null, null);
    }

    public synchronized SolarReading add(
            double v, double c, Double p, double l, Double temp, Double hum) {
        double resolvedPower = (p != null) ? p : (v * c);
        if (!Double.isFinite(v) || !Double.isFinite(c) || !Double.isFinite(resolvedPower)
                || !Double.isFinite(l) || v < 0 || v > 60 || Math.abs(c) > 30
                || Math.abs(resolvedPower) > 2000 || l < 0 || l > 150000) {
            throw new IllegalArgumentException("Reading outside accepted range.");
        }
        if (temp != null && (!Double.isFinite(temp) || temp < -40 || temp > 85)) {
            throw new IllegalArgumentException("Temperature outside accepted range.");
        }
        if (hum != null && (!Double.isFinite(hum) || hum < 0 || hum > 100)) {
            throw new IllegalArgumentException("Humidity outside accepted range.");
        }

        String status = (v == 0 && l > 1000) ? "CHECK_PANEL_OR_WIRING" : "MONITORING";
        SolarReading r = new SolarReading(v, c, resolvedPower, l, temp, hum, status);
        readings.add(r);
        if (readings.size() > 1000) {
            readings.remove(0);
        }

        try {
            Files.createDirectories(csv.getParent());
            if (!Files.exists(csv)) {
                Files.writeString(csv, "timestamp,voltage,current,lightLevel,status,power,temperature,humidity\n");
            }
            String row = r.timestamp + "," + v + "," + c + "," + l + "," + r.status + ","
                + resolvedPower + "," + (temp != null ? temp : "") + "," + (hum != null ? hum : "") + "\n";
            Files.writeString(csv, row, StandardOpenOption.APPEND);
        } catch (Exception e) {
            System.err.println("CSV save: " + e.getMessage());
        }
        return r;
    }

    public SolarReading demo() {
        double v = 12 + Math.random() * 3;
        double c = 0.15 + Math.random() * 0.55;
        double l = 5000 + Math.random() * 45000;
        double temp = 25 + Math.random() * 8;
        double hum = 45 + Math.random() * 25;
        return add(v, c, v * c, l, temp, hum);
    }
}
