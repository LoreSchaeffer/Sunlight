#include <WiFiProv.h>
#include <esp_system.h>
#include <DHT.h>
#include <RMaker.h>
#include <WiFi.h>
#include <esp_rmaker_standard_params.h>
#include <NTPClient.h>
#include <ezTime.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WebServer.h>

// Input pins
#define LIGHT_SENSOR_PIN 1
#define DHT_PIN 21
#define BRIGHTNESS_UP_PIN 5
#define BRIGHTNESS_DOWN_PIN 6

// Output pins
#define LED_PWM_PIN 0

// Time constants
#define SENSOR_READ_INTERVAL 5000 // 5 seconds
#define TIME_UPDATE_INTERVAL 1000 // 1 second
#define WEATHER_UPDATE_INTERVAL 600000 // 10 minutes

// Other constants
#define BUTTON_DEBOUNCE_MS 250
#define DEF_POWER_MODE false
#define DEF_BRIGHTNESS 20
#define BRIGHTNESS_STEP 5

const char *service_name = "Sunlight";
const char *pop = "SnLgHt_290525";

const int LEDC_CHANNEL = 0;
const int LEDC_FREQ = 5000;
const int LEDC_RESOLUTION_BITS = 8;
const int LEDC_MAX_DUTY = (1 << LEDC_RESOLUTION_BITS) - 1;

DHT dht(DHT_PIN, DHT11);

Timezone tz;

// Device and parameters for RainMaker
Device lightDevice("Light", "esp.device.lightbulb");
Param powerParam("Power", ESP_RMAKER_PARAM_POWER, value(DEF_POWER_MODE), PROP_FLAG_READ | PROP_FLAG_WRITE);
Param brightnessParam("Brightness", ESP_RMAKER_PARAM_BRIGHTNESS, value(50), PROP_FLAG_READ | PROP_FLAG_WRITE);
Param ambientLightParam("Light Level", ESP_RMAKER_PARAM_INTENSITY, value(0.0f), PROP_FLAG_READ);
Param lightNameParam("Name", ESP_RMAKER_PARAM_NAME, value("Sunlight"), PROP_FLAG_READ | PROP_FLAG_WRITE);

Device temperatureDevice("Temperature Sensor", "esp.device.temperature-sensor");
Param tempParam("Temperature", ESP_RMAKER_PARAM_TEMPERATURE, value(0.0f), PROP_FLAG_READ);
Param humidityParam("Humidity", "esp.param.humidity", value(0.0f), PROP_FLAG_READ);
Param temperatureNameParam("Name", ESP_RMAKER_PARAM_NAME, value("Temperature Sensor"),
                           PROP_FLAG_READ | PROP_FLAG_WRITE);

Node node;
Node *rainmaker_node = nullptr;

// Web Server
WebServer server(80);

// Global variables
bool currentPowerState = DEF_POWER_MODE;
int currentBrightness = 0;
float currentAmbientLight = 0.0f;
float currentTemperature = 0.0f;
float currentHumidity = 0.0f;
String currentTime;

unsigned long lastBrightnessUpPressTime = 0;
unsigned long lastBrightnessDownPressTime = 0;
unsigned long lastSensorReadTime = 0;
unsigned long lastSyncTime = 0;
unsigned long lastSyncWeather = 0;

void setPowerState(const bool power) {
    if (currentPowerState == power) return;

    currentPowerState = power;

    param_val_t powerVal;
    powerVal.val.b = currentPowerState;
    powerVal.type = RMAKER_VAL_TYPE_BOOLEAN;
    powerParam.updateAndReport(powerVal);

    if (currentPowerState) {
        ledcWrite(LEDC_CHANNEL, map(currentBrightness, 0, 100, 0, LEDC_MAX_DUTY));
        Serial.printf("LED turned ON. Brightness set to: %d%%\n", currentBrightness);
    } else {
        ledcWrite(LEDC_CHANNEL, 0);
        Serial.println("LED turned OFF. Brightness set to: 0");
    }
}

void setBrightness(const int brightness) {
    if (currentBrightness == brightness) return;

    currentBrightness = constrain(brightness, 0, 100);

    param_val_t brightnessVal;
    brightnessVal.val.i = currentBrightness;
    brightnessVal.type = RMAKER_VAL_TYPE_INTEGER;
    brightnessParam.updateAndReport(brightnessVal);

    if (currentBrightness == 0) {
        setPowerState(false);
    } else {
        ledcWrite(LEDC_CHANNEL, map(currentBrightness, 0, 100, 0, LEDC_MAX_DUTY));
        Serial.printf("Brightness set to: %d%%\n", currentBrightness);
    }
}

void setTemperature(const float temperature) {
    if (currentTemperature == temperature) return;

    currentTemperature = temperature;

    param_val_t tempVal;
    tempVal.val.f = currentTemperature;
    tempVal.type = RMAKER_VAL_TYPE_FLOAT;
    tempParam.updateAndReport(tempVal);

    Serial.printf("Temperature updated: %.1f°C\n", currentTemperature);
}

void setHumidity(const float humidity) {
    if (currentHumidity == humidity) return;

    currentHumidity = humidity;

    param_val_t humidityVal;
    humidityVal.val.f = currentHumidity;
    humidityVal.type = RMAKER_VAL_TYPE_FLOAT;
    humidityParam.updateAndReport(humidityVal);

    Serial.printf("Humidity updated: %.1f%%\n", currentHumidity);
}

void setAmbientLight(const float ambientLight) {
    if (currentAmbientLight == ambientLight) return;

    currentAmbientLight = ambientLight;

    param_val_t lightVal;
    lightVal.val.f = currentAmbientLight;
    lightVal.type = RMAKER_VAL_TYPE_FLOAT;
    ambientLightParam.updateAndReport(lightVal);

    Serial.printf("Ambient light updated: %.1f\n", currentAmbientLight);
}

void incrementBrightness() {
    setBrightness(currentBrightness + BRIGHTNESS_STEP);
}

void decrementBrightness() {
    setBrightness(currentBrightness - BRIGHTNESS_STEP);
}

// REST API Handlers
void handleGetStatus() {
    DynamicJsonDocument doc(1024);
    doc["power"] = currentPowerState;
    doc["brightness"] = currentBrightness;
    doc["temperature"] = currentTemperature;
    doc["humidity"] = currentHumidity;
    doc["ambientLight"] = currentAmbientLight;
    doc["time"] = currentTime;
    
    String response;
    serializeJson(doc, response);
    
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(200, "application/json", response);
}

void handleSetPower() {
    if (server.hasArg("state")) {
        bool powerState = server.arg("state") == "true" || server.arg("state") == "1";
        setPowerState(powerState);
        
        DynamicJsonDocument doc(256);
        doc["success"] = true;
        doc["power"] = currentPowerState;
        
        String response;
        serializeJson(doc, response);
        
        server.sendHeader("Access-Control-Allow-Origin", "*");
        server.send(200, "application/json", response);
    } else {
        server.send(400, "text/plain", "Missing 'state' parameter");
    }
}

void handleSetBrightness() {
    if (server.hasArg("value")) {
        int brightness = server.arg("value").toInt();
        setBrightness(brightness);
        
        DynamicJsonDocument doc(256);
        doc["success"] = true;
        doc["brightness"] = currentBrightness;
        
        String response;
        serializeJson(doc, response);
        
        server.sendHeader("Access-Control-Allow-Origin", "*");
        server.send(200, "application/json", response);
    } else {
        server.send(400, "text/plain", "Missing 'value' parameter");
    }
}

void handlePostData() {
    // Debug: Print request details
    Serial.println("=== POST /api/device Request Debug ===");
    Serial.printf("Method: %s\n", (server.method() == HTTP_POST) ? "POST" : "OTHER");
    Serial.printf("URI: %s\n", server.uri().c_str());
    Serial.printf("Args count: %d\n", server.args());
    Serial.printf("Headers count: %d\n", server.headers());
    
    // Print all headers for debugging
    for (int i = 0; i < server.headers(); i++) {
        Serial.printf("Header[%d]: %s = %s\n", i, server.headerName(i).c_str(), server.header(i).c_str());
    }
    
    String body = server.arg("plain");
    Serial.printf("Body length: %d\n", body.length());
    Serial.printf("Body content: %s\n", body.c_str());
    
    // Check for Content-Type header (case-insensitive)
    String contentType = "";
    bool hasContentType = false;
    
    // Search for Content-Type header with case-insensitive comparison
    for (int i = 0; i < server.headers(); i++) {
        String headerName = server.headerName(i);
        headerName.toLowerCase();
        if (headerName == "content-type") {
            contentType = server.header(i);
            hasContentType = true;
            break;
        }
    }
    
    Serial.printf("Content-Type found: %s, value: %s\n", hasContentType ? "YES" : "NO", contentType.c_str());
    
    // Fallback: If no Content-Type header found, check if body looks like JSON
    bool isJsonRequest = false;
    if (hasContentType) {
        contentType.toLowerCase();
        isJsonRequest = (contentType.indexOf("application/json") >= 0);
    } else {
        // Fallback: check if body starts with { (likely JSON)
        String body = server.arg("plain");
        body.trim();
        if (body.startsWith("{") && body.endsWith("}")) {
            Serial.println("No Content-Type header, but body looks like JSON - proceeding");
            isJsonRequest = true;
        }
    }
    
    if (isJsonRequest) {
            // Get the request body
            if (body.length() == 0) {
                Serial.println("ERROR: Empty request body");
                server.send(400, "text/plain", "Empty request body");
                return;
            }
            
            DynamicJsonDocument doc(1024);
            DeserializationError error = deserializeJson(doc, body);
            
            if (error) {
                String errorMsg = "Invalid JSON: ";
                errorMsg += error.c_str();
                Serial.printf("ERROR: %s\n", errorMsg.c_str());
                server.send(400, "text/plain", errorMsg);
                return;
            }
            
            Serial.println("JSON parsed successfully");
            
            bool changed = false;
            
            if (doc.containsKey("power")) {
                bool powerValue = doc["power"];
                Serial.printf("Setting power to: %s\n", powerValue ? "true" : "false");
                setPowerState(powerValue);
                changed = true;
            }
            
            if (doc.containsKey("brightness")) {
                int brightnessValue = doc["brightness"];
                Serial.printf("Setting brightness to: %d\n", brightnessValue);
                setBrightness(brightnessValue);
                changed = true;
            }
            
            if (changed) {
                DynamicJsonDocument response(512);
                response["success"] = true;
                response["power"] = currentPowerState;
                response["brightness"] = currentBrightness;
                
                String responseStr;
                serializeJson(response, responseStr);
                
                Serial.printf("Sending response: %s\n", responseStr.c_str());
                
                server.sendHeader("Access-Control-Allow-Origin", "*");
                server.send(200, "application/json", responseStr);
            } else {
                Serial.println("ERROR: No valid parameters provided");
                server.send(400, "text/plain", "No valid parameters provided");
            }
        } else {
            if (hasContentType) {
                Serial.printf("ERROR: Wrong content type: %s\n", contentType.c_str());
                server.send(400, "text/plain", "Content-Type must be application/json");
            } else {
                Serial.println("ERROR: Missing Content-Type header and body doesn't look like JSON");
                server.send(400, "text/plain", "Missing Content-Type header or invalid JSON format");
            }
        }
    Serial.println("=== End Debug ===");
}

void handleOptions() {
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.sendHeader("Access-Control-Allow-Methods", "GET, POST, PUT, OPTIONS");
    server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
    server.send(200);
}

void setupWebServer() {
    // GET endpoints
    server.on("/api/status", HTTP_GET, handleGetStatus);
    server.on("/api/power", HTTP_POST, handleSetPower);
    server.on("/api/brightness", HTTP_POST, handleSetBrightness);
    server.on("/api/device", HTTP_POST, handlePostData);
    
    // OPTIONS for CORS
    server.on("/api/status", HTTP_OPTIONS, handleOptions);
    server.on("/api/power", HTTP_OPTIONS, handleOptions);
    server.on("/api/brightness", HTTP_OPTIONS, handleOptions);
    server.on("/api/device", HTTP_OPTIONS, handleOptions);
    
    // 404 handler
    server.onNotFound([]() {
        server.send(404, "text/plain", "Not Found");
    });
    
    server.begin();
    Serial.println("Web server started on port 80");
    Serial.printf("Access REST API at: http://%s/api/status\n", WiFi.localIP().toString().c_str());
}

void readButtons(const unsigned long currentMillis) {
    if (digitalRead(BRIGHTNESS_UP_PIN) == LOW &&
        currentMillis - lastBrightnessUpPressTime > BUTTON_DEBOUNCE_MS) {
        incrementBrightness();
        if (!currentPowerState) setPowerState(true);

        lastBrightnessUpPressTime = currentMillis;
    }

    if (digitalRead(BRIGHTNESS_DOWN_PIN) == LOW &&
        currentMillis - lastBrightnessDownPressTime > BUTTON_DEBOUNCE_MS) {
        decrementBrightness();

        lastBrightnessDownPressTime = currentMillis;
    }
}

void readSensors(const unsigned long currentMillis) {
    if (currentMillis - lastSensorReadTime < SENSOR_READ_INTERVAL) return;

    const float humidity = dht.readHumidity();
    const float temperature = dht.readTemperature();
    const float light = analogRead(LIGHT_SENSOR_PIN);

    if (!isnan(temperature)) setTemperature(temperature);

    if (!isnan(humidity)) setHumidity(humidity);

    if (!isnan(light)) {
        // 0-10 Darkness
        // 11-30 Low Light
        // 31-70 Medium Light
        // 71-100 Bright Light

        const float lightPercent = round(100.0f * log10(1 + light) / log10(4096));
        setAmbientLight(lightPercent);
    }

    lastSensorReadTime = currentMillis;
}

void syncTime(const unsigned long currentMillis) {
    if (currentMillis - lastSyncTime < TIME_UPDATE_INTERVAL) return;
    if (WiFi.status() == WL_CONNECTED) events();

    lastSyncTime = currentMillis;

    const String newTime = tz.dateTime("H:i");
    if (currentTime == newTime) return;

    currentTime = newTime;

    Serial.printf("Current time: %s\n", currentTime.c_str());
}

void write_callback(Device *device, Param *param, const param_val_t val, void *priv_data, write_ctx_t *ctx) {
    const char *deviceName = device->getDeviceName();
    const char *paramName = param->getParamName();

    if (strcmp(paramName, "Brightness") == 0 || strcmp(paramName, ESP_RMAKER_PARAM_BRIGHTNESS) == 0) {
        setBrightness(val.val.i);
        if (!currentPowerState && val.val.i > 0) setPowerState(true);
    } else if (strcmp(paramName, "Power") == 0 || strcmp(paramName, ESP_RMAKER_PARAM_POWER) == 0) {
        setPowerState(val.val.b);
    } else if (strcmp(paramName, "Name") == 0 || strcmp(paramName, ESP_RMAKER_PARAM_NAME) == 0) {
        Serial.printf("Device name '%s' changed to: %s\n", deviceName, val.val.s);

        param_val_t nameVal;
        nameVal.val.s = val.val.s;
        nameVal.type = RMAKER_VAL_TYPE_STRING;

        if (strcmp(deviceName, "Light") == 0) {
            lightNameParam.updateAndReport(nameVal);
        } else if (strcmp(deviceName, "Temperature Sensor") == 0) {
            temperatureNameParam.updateAndReport(nameVal);
        }
    } else {
        Serial.printf("Received write for unknown parameter: %s\n", paramName);
    }
}

void initRainMakerDevices() {
    uint8_t eth_mac[6];
    esp_read_mac(eth_mac, ESP_MAC_WIFI_STA);
    char node_name_buffer[30];
    sprintf(node_name_buffer, "Sunlight-%02X%02X%02X", eth_mac[3], eth_mac[4], eth_mac[5]);

    node = RMaker.initNode(node_name_buffer, "LightController");
    rainmaker_node = &node;
    Serial.println("RainMaker Node initialized successfully");

    lightDevice.addParam(lightNameParam);
    lightDevice.addParam(powerParam);
    lightDevice.addParam(brightnessParam);
    lightDevice.addParam(ambientLightParam);
    lightDevice.addCb(write_callback);

    temperatureDevice.addParam(temperatureNameParam);
    temperatureDevice.addParam(tempParam);
    temperatureDevice.addParam(humidityParam);

    Serial.println("Light device parameters configured");

    rainmaker_node->addDevice(lightDevice);
    rainmaker_node->addDevice(temperatureDevice);

    Serial.println("All devices added to RainMaker node");
}

void setupDefaultState() {
    if (currentPowerState) {
        ledcWrite(LEDC_CHANNEL, map(currentBrightness, 0, 100, 0, LEDC_MAX_DUTY));
        Serial.printf("Initial light state: ON, Brightness: %d%%\n", currentBrightness);
    } else {
        ledcWrite(LEDC_CHANNEL, 0);
        Serial.println("Initial light state: OFF");
    }
}

void startRainMaker() {
    RMaker.enableTZService();
    RMaker.enableScenes();
    RMaker.enableSchedule();
    Serial.println("RainMaker services enabled");

    RMaker.enableSystemService(SYSTEM_SERV_FLAGS_ALL, 2, 2, 2);
    Serial.println("RainMaker system services enabled");

    Serial.printf("Starting WiFi provisioning with name: %s\n", service_name);
    WiFiProv.beginProvision(WIFI_PROV_SCHEME_SOFTAP,
                            WIFI_PROV_SCHEME_HANDLER_NONE,
                            WIFI_PROV_SECURITY_1,
                            pop, service_name);

    Serial.println("Starting RainMaker...");
    RMaker.start();
    Serial.println("RainMaker started");
}

void setup() {
    Serial.begin(115200);
    dht.begin();

    pinMode(BRIGHTNESS_UP_PIN, INPUT_PULLUP);
    pinMode(BRIGHTNESS_DOWN_PIN, INPUT_PULLUP);

    ledcSetup(LEDC_CHANNEL, LEDC_FREQ, LEDC_RESOLUTION_BITS);
    ledcAttachPin(LED_PWM_PIN, LEDC_CHANNEL);

    delay(2000);

    initRainMakerDevices();
    setupDefaultState();
    startRainMaker();

    while (WiFi.status() != WL_CONNECTED) delay(100);

    // Initialize NTP client
    waitForSync();
    tz.setLocation("Europe/Rome");
    
    // Start web server
    setupWebServer();
}

void loop() {
    const unsigned long currentMillis = millis();

    syncTime(currentMillis);
    readButtons(currentMillis);
    readSensors(currentMillis);
    
    // Handle web server requests
    server.handleClient();

    delay(10);
}
