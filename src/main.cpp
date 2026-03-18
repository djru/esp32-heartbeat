#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <time.h> 
#include <secrets.h>
#include <ArduinoOTA.h>

// constants and config
const int LED_PIN = 8; 
const int FETCH_INTERVAL_MS = 10000;
const char* const HOSTNAME = "esp32";
const char* const ntpServer = "pool.ntp.org";

// objects
WebServer server(80);
SemaphoreHandle_t dataMutex;

// state
char publicIP[16] = "Initializing...";
char privateIP[16] = "Initializing...";
char privateIPV6[40] = "Initializing...";
char startTime[32] = "Unknown";

// Helper to format memory into KB
void formatBytes(size_t bytes, char* buf, size_t buflen) {
    snprintf(buf, buflen, "%.2f KB", bytes / 1024.0);
}

// Helper for UTC time string
void getFormattedTime(char* buf, size_t buflen) {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo)) {
        strncpy(buf, "Failed to obtain time", buflen);
        buf[buflen - 1] = '\0';
        return;
    }
    strftime(buf, buflen, "%Y-%m-%d %H:%M:%S UTC", &timeinfo);
}

void handleFavicon() {
    static const char favicon[] PROGMEM = 
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 1 1'>"
        "<rect width='1' height='1' fill='black'/>"
        "</svg>";
    server.send_P(200, "image/svg+xml", favicon, sizeof(favicon) - 1);
}

void handleRoot() {
    server.sendHeader("Location", "/health", true);
    server.send(302, "text/plain", "");
}

void handleHealth() {
    char heapBuf[16], maxHeapBuf[16], timeBuf[32];
    char pubIPBuf[16], privIPBuf[16], privIPV6Buf[40];

    formatBytes(ESP.getFreeHeap(), heapBuf, sizeof(heapBuf));
    formatBytes(ESP.getMaxAllocHeap(), maxHeapBuf, sizeof(maxHeapBuf));
    getFormattedTime(timeBuf, sizeof(timeBuf));

    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50))) {
        strncpy(pubIPBuf, publicIP, sizeof(pubIPBuf));
        strncpy(privIPBuf, privateIP, sizeof(privIPBuf));
        strncpy(privIPV6Buf, privateIPV6, sizeof(privIPV6Buf));
        xSemaphoreGive(dataMutex);
    } else {
        strncpy(pubIPBuf, "unavailable", sizeof(pubIPBuf));
        strncpy(privIPBuf, "unavailable", sizeof(privIPBuf));
        strncpy(privIPV6Buf, "unavailable", sizeof(privIPV6Buf));
    }

    char message[2048];
    snprintf(message, sizeof(message),
        "<!DOCTYPE html><html><head>"
        "<meta charset='utf-8'>"
        "<meta http-equiv='refresh' content='10'>"
        "<link rel='icon' type='image/svg+xml' href='/favicon.ico'>"
        "<title>%s</title>"
        "<style>"
        "*{box-sizing:border-box;margin:0;padding:0;}"
        "body{font-family:monospace;background:#ffffff;color:#1a1a1a;padding:2rem;}"
        "h1{font-size:1rem;color:#999;margin-bottom:1.5rem;font-weight:400;}"
        ".section{margin-bottom:1.5rem;}"
        ".label{font-size:0.75rem;color:#bbb;margin-bottom:0.2rem;}"
        ".value{font-size:1rem;color:#1a1a1a;}"
        "</style>"
        "</head><body>"
        "<h1>%s</h1>"
        "<div class='section'>"
        "<div class='label'>free heap</div><div class='value'>%s</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>max heap block</div><div class='value'>%s</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>cpu frequency</div><div class='value'>%u MHz</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>current time</div><div class='value'>%s</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>uptime</div><div class='value'>%.1fs</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>public ip</div><div class='value'>%s</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>local ip</div><div class='value'>%s</div>"
        "</div>"
        "<div class='section'>"
        "<div class='label'>local ipv6</div><div class='value'>%s</div>"
        "</div>"
        "</body></html>",
        HOSTNAME,
        HOSTNAME,
        heapBuf,
        maxHeapBuf,
        ESP.getCpuFreqMHz(),
        timeBuf,
        millis() / 1000.0,
        pubIPBuf,
        privIPBuf,
        privIPV6Buf
    );

    server.send(200, "text/html", message);
}

void serverTask(void *pvParameters) {
    for (;;) {
        server.handleClient();
        vTaskDelay(pdMS_TO_TICKS(5)); 
    }
}

void workerTask(void *pvParameters) {
    for (;;) {
        if (WiFi.status() == WL_CONNECTED) {
            digitalWrite(LED_PIN, HIGH);
            vTaskDelay(pdMS_TO_TICKS(50));
            digitalWrite(LED_PIN, LOW);

            HTTPClient http;
            http.begin("http://checkip.amazonaws.com");
            int code = http.GET();
            if (code == 200) {
                String ip = http.getString();
                ip.trim();
                if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100))) {
                    strncpy(publicIP, ip.c_str(), sizeof(publicIP) - 1);
                    publicIP[sizeof(publicIP) - 1] = '\0';
                    xSemaphoreGive(dataMutex);
                }
            }
            http.end();
        }

        if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100))) {
            strncpy(privateIP, WiFi.localIP().toString().c_str(), sizeof(privateIP) - 1);
            privateIP[sizeof(privateIP) - 1] = '\0';
            strncpy(privateIPV6, WiFi.localIPv6().toString().c_str(), sizeof(privateIPV6) - 1);
            privateIPV6[sizeof(privateIPV6) - 1] = '\0';
            xSemaphoreGive(dataMutex);
        }

        vTaskDelay(pdMS_TO_TICKS(FETCH_INTERVAL_MS));
    }
}

void setupWifi(){
    WiFi.setSleep(false);
    WiFi.begin(ssid, password);
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    WiFi.enableIpV6();
}

void setupNTP(){
    configTime(0, 0, ntpServer);
    struct tm timeinfo;
    while (!getLocalTime(&timeinfo)) delay(500);
    if (timeinfo.tm_year < 100) {
        strncpy(startTime, "NTP Error", sizeof(startTime));
    } else {
        strftime(startTime, sizeof(startTime), "%Y-%m-%d %H:%M:%S UTC", &timeinfo);
    }
}

void setupOTA() {
    ArduinoOTA.setHostname(HOSTNAME);
    ArduinoOTA.setPassword(otaPassword);

    ArduinoOTA.onStart([]() {
        Serial.println("OTA Start");
    });
    ArduinoOTA.onEnd([]() {
        Serial.println("OTA End");
    });
    ArduinoOTA.onError([](ota_error_t error) {
        Serial.printf("OTA Error[%u]\n", error);
    });

    ArduinoOTA.begin();
}

void otaTask(void *pvParameters) {
    for (;;) {
        ArduinoOTA.handle();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void setup() {
    Serial.begin(115200);
    pinMode(LED_PIN, OUTPUT);
    delay(2000); 

    dataMutex = xSemaphoreCreateMutex();

    setupWifi();
    setupNTP();

    if (MDNS.begin(HOSTNAME)) {
        MDNS.addService("http", "tcp", 80);
    }

    server.on("/health", handleHealth);
    server.on("/favicon.ico", handleFavicon);
    server.on("/", handleRoot);
    server.begin();

    setupOTA();

    xTaskCreate(otaTask, "OTA", 4096, NULL, 1, NULL);
    xTaskCreate(serverTask, "WebServer", 8192, NULL, 1, NULL);
    xTaskCreate(workerTask, "DataWorker", 4096, NULL, 1, NULL);
}

void loop() { vTaskDelete(NULL); }