#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <DHTesp.h>
#include <ESP32Servo.h>

// ============================================================
// Configurações – altere conforme sua rede e broker
// ============================================================
const char* WIFI_SSID     = "iPhone de Bruno";
const char* WIFI_PASSWORD = "70707070";
const char* MQTT_BROKER   = "broker.hivemq.com";
const int   MQTT_PORT     = 1883;
const char* MQTT_CLIENT   = "esp32_t2_monitor";

// ============================================================
// Tópicos MQTT
// ============================================================
// Publicação (ESP32 → PC)
const char* TOPIC_TEMPERATURA = "t2/temperatura";
const char* TOPIC_PIR         = "t2/pir";
const char* TOPIC_LDR         = "t2/ldr";
const char* TOPIC_DISTANCIA   = "t2/distancia";

// Subscrição (PC → ESP32)
const char* TOPIC_CMD_MONITORAMENTO = "t2/cmd/monitoramento";
const char* TOPIC_CMD_SERVO         = "t2/cmd/servo";

// ============================================================
// Pinagem
// ============================================================
#define PIN_DHT     4
#define PIN_PIR     13
#define PIN_LDR     34   // ADC1
#define PIN_TRIG    5
#define PIN_ECHO    18
#define PIN_SERVO   19
#define PIN_BUZZER  23
#define PIN_LED     22

// ============================================================
// Objetos globais
// ============================================================
WiFiClient   wifiClient;
PubSubClient mqttClient(wifiClient);
DHTesp       dht;
Servo        servo;

// Flags compartilhadas entre tasks (acesso atômico suficiente para bool)
volatile bool monitoramentoAtivo = true;
volatile bool servoAtivo         = false;

// Mutex para proteger o mqttClient (não é thread-safe)
SemaphoreHandle_t xMqttMutex;

// ============================================================
// Protótipos
// ============================================================
void connectWiFi();
void connectMQTT();
float medirDistancia();
void mqttCallback(char* topic, byte* payload, unsigned int length);

void taskMQTT(void* pvParameters);
void taskSensores(void* pvParameters);
void taskUltrassonico(void* pvParameters);
void taskServomotor(void* pvParameters);

// ============================================================
// Setup
// ============================================================
void setup() {
    Serial.begin(115200);

    // Configuração de pinos
    // INPUT_PULLDOWN: garante LOW quando o sensor PIR está desconectado
    pinMode(PIN_PIR,    INPUT_PULLDOWN);
    pinMode(PIN_TRIG,   OUTPUT);
    pinMode(PIN_ECHO,   INPUT);
    pinMode(PIN_BUZZER, OUTPUT);
    pinMode(PIN_LED,    OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED,    LOW);

    // Sensor DHT
    dht.setup(PIN_DHT, DHTesp::DHT22);

    // Servo começa na posição central
    servo.attach(PIN_SERVO);
    servo.write(90);

    // Mutex MQTT
    xMqttMutex = xSemaphoreCreateMutex();

    // Conexões
    connectWiFi();
    mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
    mqttClient.setCallback(mqttCallback);
    connectMQTT();

    // Criação das tasks FreeRTOS
    // Prioridades: MQTT loop = 3 (mais alta), sensores = 2, ultrass. = 2, servo = 1
    xTaskCreate(taskMQTT,        "MQTT",       4096, NULL, 3, NULL);
    xTaskCreate(taskSensores,    "Sensores",   4096, NULL, 2, NULL);
    xTaskCreate(taskUltrassonico,"Ultrassonico",2048, NULL, 2, NULL);
    xTaskCreate(taskServomotor,  "Servo",      2048, NULL, 1, NULL);
}

void loop() {
    // Vazio – tudo gerenciado pelo FreeRTOS
    vTaskDelay(portMAX_DELAY);
}

// ============================================================
// Conexões
// ============================================================
void connectWiFi() {
    Serial.print("[WiFi] Conectando a ");
    Serial.println(WIFI_SSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    while (WiFi.status() != WL_CONNECTED) {
        vTaskDelay(pdMS_TO_TICKS(500));
        Serial.print(".");
    }
    Serial.print("\n[WiFi] Conectado. IP: ");
    Serial.println(WiFi.localIP());
}

void connectMQTT() {
    while (!mqttClient.connected()) {
        Serial.print("[MQTT] Conectando ao broker...");
        if (mqttClient.connect(MQTT_CLIENT)) {
            Serial.println(" conectado!");
            mqttClient.subscribe(TOPIC_CMD_MONITORAMENTO);
            mqttClient.subscribe(TOPIC_CMD_SERVO);
            Serial.println("[MQTT] Subscrições OK");
        } else {
            Serial.printf(" falhou (rc=%d). Tentando em 3s...\n", mqttClient.state());
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
}

// ============================================================
// Callback MQTT – chamado pela task MQTT ao chegar mensagem
// ============================================================
void mqttCallback(char* topic, byte* payload, unsigned int length) {
    char msg[64];
    unsigned int len = min(length, (unsigned int)63);
    memcpy(msg, payload, len);
    msg[len] = '\0';

    String topicStr = String(topic);
    String msgStr   = String(msg);

    Serial.printf("[MQTT] Recebido [%s]: %s\n", topic, msg);

    if (topicStr == TOPIC_CMD_MONITORAMENTO) {
        monitoramentoAtivo = (msgStr == "ON");
        Serial.println("[CMD] Monitoramento: " + msgStr);
    } else if (topicStr == TOPIC_CMD_SERVO) {
        servoAtivo = (msgStr == "ON");
        Serial.println("[CMD] Servo: " + msgStr);
    }
}

// ============================================================
// Task MQTT – mantém conexão e processa mensagens
// ============================================================
void taskMQTT(void* pvParameters) {
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) {
            connectWiFi();
        }
        if (!mqttClient.connected()) {
            connectMQTT();
        }
        if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(100))) {
            mqttClient.loop();
            xSemaphoreGive(xMqttMutex);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ============================================================
// Task Sensores – PIR, LDR, Temperatura (a cada 2 s)
// ============================================================
void taskSensores(void* pvParameters) {
    char buffer[16];

    for (;;) {
        if (monitoramentoAtivo) {
            // ---- Temperatura (DHT22) ----
            TempAndHumidity data = dht.getTempAndHumidity();
            if (!isnan(data.temperature)) {
                snprintf(buffer, sizeof(buffer), "%.1f", data.temperature);
                if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                    mqttClient.publish(TOPIC_TEMPERATURA, buffer);
                    xSemaphoreGive(xMqttMutex);
                }
                Serial.printf("[Sensor] Temperatura: %s°C\n", buffer);
            } else {
                Serial.println("[Sensor] DHT: leitura inválida");
            }

            // ---- PIR (detecção de movimento) ----
            int pir = digitalRead(PIN_PIR);
            if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                mqttClient.publish(TOPIC_PIR, pir ? "1" : "0");
                xSemaphoreGive(xMqttMutex);
            }

            // LED espelha estado do PIR; buzzer bipa 500 ms na detecção
            digitalWrite(PIN_LED, pir ? HIGH : LOW);
            if (pir) {
                Serial.println("[PIR] Invasão detectada! Buzzer acionado.");
                digitalWrite(PIN_BUZZER, HIGH);
                vTaskDelay(pdMS_TO_TICKS(500));
                digitalWrite(PIN_BUZZER, LOW);
            }

            // ---- LDR (luminosidade) ----
            int ldr = analogRead(PIN_LDR);
            snprintf(buffer, sizeof(buffer), "%d", ldr);
            if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                mqttClient.publish(TOPIC_LDR, buffer);
                xSemaphoreGive(xMqttMutex);
            }
            Serial.printf("[Sensor] PIR: %d | LDR: %d\n", pir, ldr);
        }

        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

// ============================================================
// Task Ultrass. – HC-SR04 (a cada 1 s)
// ============================================================
float medirDistancia() {
    digitalWrite(PIN_TRIG, LOW);
    delayMicroseconds(2);
    digitalWrite(PIN_TRIG, HIGH);
    delayMicroseconds(10);
    digitalWrite(PIN_TRIG, LOW);

    long duracao = pulseIn(PIN_ECHO, HIGH, 30000UL); // timeout 30 ms (~510 cm)
    if (duracao == 0) return -1.0f;                   // sem eco = fora do alcance
    return duracao * 0.034f / 2.0f;
}

void taskUltrassonico(void* pvParameters) {
    char buffer[10];

    for (;;) {
        if (monitoramentoAtivo) {
            float dist = medirDistancia();
            if (dist > 0) {
                snprintf(buffer, sizeof(buffer), "%.1f", dist);
                if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                    mqttClient.publish(TOPIC_DISTANCIA, buffer);
                    xSemaphoreGive(xMqttMutex);
                }
                Serial.printf("[Sensor] Distância: %s cm\n", buffer);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// ============================================================
// Task Servo – varre 0°→180°→0° quando ativo
// ============================================================
void taskServomotor(void* pvParameters) {
    int angulo   = 90;
    int direcao  = 1;    // +1 = crescendo, -1 = decrescendo

    for (;;) {
        if (servoAtivo) {
            servo.write(angulo);
            angulo += 5 * direcao;
            if (angulo >= 180) { angulo = 180; direcao = -1; }
            if (angulo <= 0)   { angulo = 0;   direcao =  1; }
            vTaskDelay(pdMS_TO_TICKS(50));   // 50 ms → ~2 s por varredura completa
        } else {
            servo.write(90);                 // posição neutra quando inativo
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
   }
