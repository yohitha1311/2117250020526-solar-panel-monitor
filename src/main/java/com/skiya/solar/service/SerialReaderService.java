package com.skiya.solar.service;

import com.fasterxml.jackson.databind.ObjectMapper;
import com.fazecast.jSerialComm.SerialPort;
import com.skiya.solar.controller.SolarController;
import jakarta.annotation.PostConstruct;
import jakarta.annotation.PreDestroy;
import org.springframework.beans.factory.annotation.Value;
import org.springframework.stereotype.Service;

import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardCopyOption;
import java.time.Instant;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.stream.Collectors;

@Service
public class SerialReaderService {
    private static final int MAX_LINE_LENGTH = 4096;
    private static final List<String> ESP32_USB_HINTS = List.of(
        "cp210", "ch340", "ch9102", "ftdi", "silicon labs", "usb serial", "uart", "esp32"
    );

    static {
        prepareWindowsNativeLibrary();
    }

    private final SolarDataService solarDataService;
    private final ObjectMapper objectMapper;
    private final boolean enabled;
    private final String configuredPort;
    private final int baudRate;
    private final boolean autoDetect;
    private final long reconnectIntervalMs;

    private final AtomicBoolean running = new AtomicBoolean(false);
    private Thread readerThread;
    private volatile SerialPort activePort;

    private volatile boolean connected = false;
    private volatile String activePortName = null;
    private volatile String statusMessage = "Initializing USB Serial reader...";
    private volatile Instant lastReadingAt = null;
    private volatile long framesReceived = 0;

    public SerialReaderService(
            SolarDataService solarDataService,
            ObjectMapper objectMapper,
            @Value("${solar.serial.enabled:true}") boolean enabled,
            @Value("${solar.serial.port:COM5}") String configuredPort,
            @Value("${solar.serial.baud-rate:115200}") int baudRate,
            @Value("${solar.serial.auto-detect:true}") boolean autoDetect,
            @Value("${solar.serial.reconnect-interval-ms:3000}") long reconnectIntervalMs) {
        this.solarDataService = solarDataService;
        this.objectMapper = objectMapper;
        this.enabled = enabled;
        this.configuredPort = configuredPort;
        this.baudRate = baudRate;
        this.autoDetect = autoDetect;
        this.reconnectIntervalMs = reconnectIntervalMs;
    }

    @PostConstruct
    public void start() {
        if (!enabled) {
            statusMessage = "USB Serial reader disabled (solar.serial.enabled=false)";
            return;
        }
        if (running.compareAndSet(false, true)) {
            readerThread = new Thread(this::readLoop, "solar-serial-reader");
            readerThread.setDaemon(true);
            readerThread.start();
        }
    }

    @PreDestroy
    public void stop() {
        running.set(false);
        closeActivePort();
        if (readerThread != null) {
            readerThread.interrupt();
        }
    }

    public SerialStatus getStatus() {
        return new SerialStatus(
            enabled,
            connected,
            activePortName,
            configuredPort,
            baudRate,
            statusMessage,
            lastReadingAt,
            framesReceived
        );
    }

    // Processes one newline-terminated line from the ESP32 serial stream.
    // Returns true if a sensor reading JSON frame was parsed and stored.
    public boolean processLine(String rawLine) {
        if (rawLine == null) {
            return false;
        }
        String line = rawLine.trim();
        if (line.isEmpty()) {
            return false;
        }

        String json;
        if (line.startsWith("DATA:")) {
            json = line.substring("DATA:".length()).trim();
        } else if (line.startsWith("{") && line.endsWith("}")) {
            json = line;
        } else {
            return false;
        }

        try {
            SolarController.Payload p = objectMapper.readValue(json, SolarController.Payload.class);
            solarDataService.add(p.voltage, p.current, p.power, p.lightLevel, p.temperature, p.humidity);
            framesReceived++;
            lastReadingAt = Instant.now();
            if (activePortName != null) {
                statusMessage = "Receiving readings on " + activePortName + " (" + baudRate + " baud)";
            } else {
                statusMessage = "Receiving readings";
            }
            return true;
        } catch (Exception e) {
            System.err.println("[SERIAL] Failed to process JSON line '" + json + "': " + e.getMessage());
            statusMessage = "Connected on " + (activePortName != null ? activePortName : configuredPort)
                + " (last frame error: " + e.getMessage() + ")";
            return false;
        }
    }

    private void readLoop() {
        byte[] buffer = new byte[512];
        StringBuilder lineBuffer = new StringBuilder();

        while (running.get()) {
            SerialPort port;
            try {
                port = selectPort();
            } catch (Throwable t) {
                connected = false;
                activePortName = null;
                statusMessage = "Serial initialization error: " + t.getMessage();
                System.err.println("[SERIAL] " + statusMessage);
                sleepQuietly(reconnectIntervalMs);
                continue;
            }
            if (port == null) {
                connected = false;
                activePortName = null;
                sleepQuietly(reconnectIntervalMs);
                continue;
            }

            configurePort(port);
            if (!port.openPort()) {
                connected = false;
                activePortName = null;
                statusMessage = "Could not open " + port.getSystemPortName()
                    + " (close Arduino Serial Monitor if open)";
                sleepQuietly(reconnectIntervalMs);
                continue;
            }

            activePort = port;
            activePortName = port.getSystemPortName();
            connected = true;
            statusMessage = "Connected to " + activePortName + " (" + baudRate + " baud)";
            lineBuffer.setLength(0);
            System.out.println("[SERIAL] " + statusMessage);

            try {
                while (running.get() && port.isOpen()) {
                    int bytesRead = port.readBytes(buffer, buffer.length);
                    if (bytesRead < 0) {
                        statusMessage = "Disconnected from " + activePortName;
                        break;
                    }
                    if (bytesRead == 0) {
                        continue;
                    }

                    String chunk = new String(buffer, 0, bytesRead, StandardCharsets.UTF_8);
                    for (int i = 0; i < chunk.length(); i++) {
                        char ch = chunk.charAt(i);
                        if (ch == '\n') {
                            processLine(lineBuffer.toString());
                            lineBuffer.setLength(0);
                        } else if (ch != '\r') {
                            if (lineBuffer.length() < MAX_LINE_LENGTH) {
                                lineBuffer.append(ch);
                            } else {
                                lineBuffer.setLength(0);
                            }
                        }
                    }
                }
            } catch (Exception e) {
                statusMessage = "Serial error on " + activePortName + ": " + e.getMessage();
                System.err.println("[SERIAL] " + statusMessage);
            } finally {
                closeActivePort();
                connected = false;
                activePortName = null;
            }

            sleepQuietly(reconnectIntervalMs);
        }
    }

    private SerialPort selectPort() {
        SerialPort[] ports = SerialPort.getCommPorts();
        if (ports.length == 0) {
            statusMessage = "No serial COM ports detected (connect ESP32 via USB)";
            return null;
        }

        if (configuredPort != null && !configuredPort.isBlank()) {
            String target = configuredPort.trim();
            for (SerialPort port : ports) {
                if (port.getSystemPortName().equalsIgnoreCase(target)) {
                    return port;
                }
            }
        }

        if (autoDetect) {
            for (SerialPort port : ports) {
                String desc = (port.getPortDescription() + " " + port.getDescriptivePortName())
                    .toLowerCase(Locale.ROOT);
                for (String hint : ESP32_USB_HINTS) {
                    if (desc.contains(hint)) {
                        return port;
                    }
                }
            }
        }

        String available = Arrays.stream(ports)
            .map(SerialPort::getSystemPortName)
            .collect(Collectors.joining(", "));
        statusMessage = "Waiting for ESP32 on " + configuredPort + " (found: " + available + ")";
        return null;
    }

    private void configurePort(SerialPort port) {
        port.setBaudRate(baudRate);
        port.setNumDataBits(8);
        port.setNumStopBits(SerialPort.ONE_STOP_BIT);
        port.setParity(SerialPort.NO_PARITY);
        port.setComPortTimeouts(SerialPort.TIMEOUT_READ_SEMI_BLOCKING, 1000, 0);
    }

    private void closeActivePort() {
        SerialPort port = activePort;
        activePort = null;
        if (port != null && port.isOpen()) {
            port.closePort();
        }
    }

    private static void sleepQuietly(long millis) {
        try {
            Thread.sleep(millis);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    // Work around jSerialComm's Windows native loader marking aarch64 DLLs
    // read-only in %TEMP% before reaching x86_64. Extracting only the host
    // architecture's DLL into a dedicated writable directory avoids AccessDenied.
    private static void prepareWindowsNativeLibrary() {
        if (!System.getProperty("jSerialComm.library.path", "").isEmpty()) {
            return;
        }
        String os = System.getProperty("os.name", "").toLowerCase(Locale.ROOT);
        if (!os.contains("win")) {
            return;
        }
        String arch = System.getProperty("os.arch", "").toLowerCase(Locale.ROOT);
        String archFolder;
        if (arch.contains("amd64") || arch.contains("x86_64")) {
            archFolder = "x86_64";
        } else if (arch.contains("aarch64") || arch.contains("arm64")) {
            archFolder = "aarch64";
        } else if (arch.contains("86")) {
            archFolder = "x86";
        } else {
            return;
        }

        String resourcePath = "/Windows/" + archFolder + "/jSerialComm.dll";
        try (InputStream in = SerialReaderService.class.getResourceAsStream(resourcePath)) {
            if (in == null) {
                return;
            }
            Path nativeDir = Paths.get(System.getProperty("java.io.tmpdir"), "solar-panel-monitor-jserialcomm");
            Files.createDirectories(nativeDir);
            Path targetDll = nativeDir.resolve("jSerialComm.dll");
            Files.copy(in, targetDll, StandardCopyOption.REPLACE_EXISTING);
            System.setProperty("jSerialComm.library.path", nativeDir.toAbsolutePath().toString());
        } catch (Exception e) {
            System.err.println("[SERIAL] Could not pre-extract jSerialComm native DLL: " + e.getMessage());
        }
    }

    public static class SerialStatus {
        public final boolean enabled;
        public final boolean connected;
        public final String portName;
        public final String configuredPort;
        public final int baudRate;
        public final String message;
        public final Instant lastReadingAt;
        public final long framesReceived;

        public SerialStatus(
                boolean enabled,
                boolean connected,
                String portName,
                String configuredPort,
                int baudRate,
                String message,
                Instant lastReadingAt,
                long framesReceived) {
            this.enabled = enabled;
            this.connected = connected;
            this.portName = portName;
            this.configuredPort = configuredPort;
            this.baudRate = baudRate;
            this.message = message;
            this.lastReadingAt = lastReadingAt;
            this.framesReceived = framesReceived;
        }
    }
}
