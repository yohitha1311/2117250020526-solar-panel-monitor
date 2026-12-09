package com.skiya.solar.model;

import java.time.Instant;

public class SolarReading {
    public Instant timestamp;
    public double voltage;
    public double current;
    public double power;
    public double lightLevel;
    public Double temperature;
    public Double humidity;
    public String status;

    public SolarReading() {}

    public SolarReading(double v, double c, double l, String s) {
        this(v, c, v * c, l, null, null, s);
    }

    public SolarReading(double v, double c, double p, double l, Double temp, Double hum, String s) {
        this.timestamp = Instant.now();
        this.voltage = v;
        this.current = c;
        this.power = p;
        this.lightLevel = l;
        this.temperature = temp;
        this.humidity = hum;
        this.status = s;
    }
}
