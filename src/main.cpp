#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <time.h> 
#include <secrets.h>

const int LED_PIN = 8; 
const int FETCH_INTERVAL_MS = 10000;
const char* HOSTNAME = "esp32";
const char* ntpServer = "pool.ntp.org";

WebServer server(80);
SemaphoreHandle_t dataMutex;
String lastPublicIP = "Initializing...";
String startTimeStr = "Unknown";
int lastHttpCode = 0;

// Helper to format memory into KB
String formatBytes(size_t bytes) {
    return String(bytes / 1024.0, 2) + " KB";
}

// Helper for UTC time string
String getFormattedTime() {
    struct tm timeinfo;
    if(!getLocalTime(&timeinfo)){
        return "Failed to obtain time";
    }
    char timeStringBuff[50];
    strftime(timeStringBuff, sizeof(timeStringBuff), "%Y-%m-%d %H:%M:%S UTC", &timeinfo);
    return String(timeStringBuff);
}

void handleHealth() {
    String message = "";
    
    // --- System Diagnostics ---
    message += "Free Heap: " + formatBytes(ESP.getFreeHeap()) + "\n";
    message += "CPU Frequency: " + String(ESP.getCpuFreqMHz()) + " MHz\n\n";
    
    // --- Network & Time ---
    message += "Current Time: " + getFormattedTime() + "\n";
    message += "Uptime: " + String(millis() / 1000.0) + "s\n\n";

    message += "Hostname: http://" + String(HOSTNAME) + ".local\n";
    if (xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50))) {
        message += "Public IP: " + lastPublicIP + "\n";
        xSemaphoreGive(dataMutex);
    }
    
    message += "Local IP: " + WiFi.localIP().toString() + "\n";
    
    server.send(200, "text/plain", message);
}

// Tasks remain as Priority 1 for smooth round-robin on single core
void serverTask(void *pvParameters) {
    for (;;) {
        server.handleClient();
        vTaskDelay(pdMS_TO_TICKS(100)); 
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
            int httpCode = http.GET();
            if (xSemaphoreTake(dataMutex, portMAX_DELAY)) {
                lastHttpCode = httpCode;
                if (httpCode == 200) {
                    lastPublicIP = http.getString();
                    lastPublicIP.trim(); 
                }
                xSemaphoreGive(dataMutex);
            }
            http.end();
        }
        vTaskDelay(pdMS_TO_TICKS(FETCH_INTERVAL_MS));
    }
}

void setup() {
    Serial.begin(115200);
    pinMode(LED_PIN, OUTPUT);
    delay(2000); 

    dataMutex = xSemaphoreCreateMutex();

    WiFi.begin(ssid, password);
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    
    configTime(0, 0, ntpServer);
    struct tm timeinfo;
    while(!getLocalTime(&timeinfo)) delay(500);
    startTimeStr = (timeinfo.tm_year < 100) ? "NTP Error" : String(asctime(&timeinfo));

    if (MDNS.begin(HOSTNAME)) {
        MDNS.addService("http", "tcp", 80);
    }

    server.on("/health", handleHealth);
    server.begin();

    xTaskCreate(serverTask, "WebServer", 4096, NULL, 1, NULL);
    xTaskCreate(workerTask, "DataWorker", 4096, NULL, 1, NULL);
}

void loop() { vTaskDelete(NULL); }