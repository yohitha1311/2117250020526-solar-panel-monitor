package com.skiya.solar.controller;

import com.skiya.solar.model.SolarReading;
import com.skiya.solar.service.SerialReaderService;
import com.skiya.solar.service.SolarDataService;
import org.springframework.http.HttpStatus;
import org.springframework.web.bind.annotation.*;
import org.springframework.web.server.ResponseStatusException;
import java.util.List;

@RestController
@RequestMapping("/api/solar")
public class SolarController {
    private final SolarDataService service;
    private final SerialReaderService serialReaderService;

    public SolarController(SolarDataService s, SerialReaderService serialReaderService) {
        this.service = s;
        this.serialReaderService = serialReaderService;
    }

    @GetMapping("/latest")
    public SolarReading latest() {
        return service.latest();
    }

    @GetMapping("/readings")
    public List<SolarReading> all() {
        return service.all();
    }

    @GetMapping("/serial-status")
    public SerialReaderService.SerialStatus serialStatus() {
        return serialReaderService.getStatus();
    }

    @PostMapping("/data")
    public SolarReading receive(@RequestBody Payload p) {
        try {
            return service.add(p.voltage, p.current, p.power, p.lightLevel, p.temperature, p.humidity);
        } catch (IllegalArgumentException e) {
            throw new ResponseStatusException(HttpStatus.BAD_REQUEST, e.getMessage());
        }
    }

    @PostMapping("/demo")
    public SolarReading demo() {
        return service.demo();
    }

    public static class Payload {
        public double voltage;
        public double current;
        public Double power;
        public double lightLevel;
        public Double temperature;
        public Double humidity;
    }
}
