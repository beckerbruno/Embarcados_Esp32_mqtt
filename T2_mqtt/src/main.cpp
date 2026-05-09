#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <DHTesp.h>
#include <ESP32Servo.h>
#include <Preferences.h>

// ============================================================
// Configurações
// ============================================================
const char* WIFI_SSID     = "Ivete_EXT";
const char* WIFI_PASSWORD = "Ivete2100@";
const char* MQTT_BROKER   = "broker.hivemq.com";
const int   MQTT_PORT     = 1883;
const char* MQTT_CLIENT   = "esp32_galpao1";

// ============================================================
// Tópicos MQTT — conforme diagrama do memorial
// ============================================================
// Publicação (ESP32 → Broker)
const char* TOPIC_TEMPERATURA  = "galpao1/temperatura";
const char* TOPIC_PRESENCA     = "galpao1/presenca";
const char* TOPIC_LUMINOSIDADE = "galpao1/luminosidade";
const char* TOPIC_ULTRASSOM    = "galpao1/ultrassom";
const char* TOPIC_STATUS       = "galpao1/status";
const char* TOPIC_ALARME       = "galpao1/alarme";

// Subscrição (Broker → ESP32)
const char* TOPIC_CMD_ARMAR   = "galpao1/comando/armar";
const char* TOPIC_CMD_SERVO   = "galpao1/comando/servo";
const char* TOPIC_CMD_BUZZER  = "galpao1/comando/buzzer";
const char* TOPIC_CMD_CONFIG  = "galpao1/comando/config";

// ============================================================
// Pinagem
// ============================================================
#define PIN_DHT    4
#define PIN_PIR    13
#define PIN_LDR    34   // ADC1
#define PIN_TRIG   5
#define PIN_ECHO   18
#define PIN_SERVO  19
#define PIN_BUZZER 23
#define PIN_LED    22

// ============================================================
// FSM — Máquina de Estados
// ============================================================
enum Estado { DESARMADO, ARMADO, ALARME };

// Acesso atômico é seguro em ARM Cortex-M para tipos de 32-bit
volatile Estado estadoAtual = DESARMADO;

// Flag para publicar galpao1/status fora do contexto do callback
// (evita deadlock: callback é chamado enquanto o mutex MQTT está tomado)
volatile bool statusPendente = false;

// ============================================================
// Objetos globais
// ============================================================
WiFiClient   wifiClient;
PubSubClient mqttClient(wifiClient);
DHTesp       dht;
Servo        servo;
Preferences  prefs;

volatile bool servoAtivo = false;

SemaphoreHandle_t xMqttMutex;

// ============================================================
// Protótipos
// ============================================================
void connectWiFi();
void connectMQTT();
void publishStatus();
void salvarEstado();
void transicionarEstado(Estado novoEstado, bool persistir = false);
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

    // NVS — restaura último estado persistido
    prefs.begin("galpao", true);  // true = somente leitura
    estadoAtual = (Estado)prefs.getInt("estado", DESARMADO);
    servoAtivo  = prefs.getBool("servo",  false);
    prefs.end();
    Serial.printf("[NVS] Estado restaurado: %d | Servo: %d\n", (int)estadoAtual, (int)servoAtivo);

    // INPUT_PULLDOWN: garante LOW quando o PIR está desconectado
    pinMode(PIN_PIR,    INPUT_PULLDOWN);
    pinMode(PIN_TRIG,   OUTPUT);
    pinMode(PIN_ECHO,   INPUT);
    pinMode(PIN_BUZZER, OUTPUT);
    pinMode(PIN_LED,    OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED,    LOW);

    dht.setup(PIN_DHT, DHTesp::DHT22);

    servo.attach(PIN_SERVO);
    servo.write(90);

    xMqttMutex = xSemaphoreCreateMutex();

    connectWiFi();
    mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
    mqttClient.setCallback(mqttCallback);
    connectMQTT();

    // Prioridades: MQTT = 3, Sensores = 2, Ultrassônico = 2, Servo = 1
    xTaskCreate(taskMQTT,         "MQTT",        4096, NULL, 3, NULL);
    xTaskCreate(taskSensores,     "Sensores",    4096, NULL, 2, NULL);
    xTaskCreate(taskUltrassonico, "Ultrassonico",2048, NULL, 2, NULL);
    xTaskCreate(taskServomotor,   "Servo",       2048, NULL, 1, NULL);
}

void loop() {
    vTaskDelay(portMAX_DELAY);
}

// ============================================================
// Conexões
// ============================================================
void connectWiFi() {
    Serial.printf("[WiFi] Conectando a %s\n", WIFI_SSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    while (WiFi.status() != WL_CONNECTED) {
        vTaskDelay(pdMS_TO_TICKS(500));
        Serial.print(".");
    }
    Serial.printf("\n[WiFi] Conectado. IP: %s\n", WiFi.localIP().toString().c_str());
}

void connectMQTT() {
    while (!mqttClient.connected()) {
        Serial.print("[MQTT] Conectando ao broker...");
        if (mqttClient.connect(MQTT_CLIENT)) {
            Serial.println(" conectado!");
            mqttClient.subscribe(TOPIC_CMD_ARMAR);
            mqttClient.subscribe(TOPIC_CMD_SERVO);
            mqttClient.subscribe(TOPIC_CMD_BUZZER);
            mqttClient.subscribe(TOPIC_CMD_CONFIG);
            Serial.println("[MQTT] Subscrições OK");
            // Publica status retido para o supervisório conhecer o estado ao conectar
            publishStatus();
        } else {
            Serial.printf(" falhou (rc=%d). Tentando em 3s...\n", mqttClient.state());
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
}

// ============================================================
// Publica galpao1/status com flag retained
// Deve ser chamada FORA do contexto do callback MQTT
// ============================================================
void publishStatus() {
    const char* label;
    switch (estadoAtual) {
        case ARMADO:  label = "ARMADO";    break;
        case ALARME:  label = "ALARME";    break;
        default:      label = "DESARMADO"; break;
    }
    if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
        mqttClient.publish(TOPIC_STATUS, label, true);  // retained
        xSemaphoreGive(xMqttMutex);
    }
    Serial.printf("[FSM] Status publicado: %s\n", label);
}

// ============================================================
// Persiste estado ARMADO/DESARMADO no NVS
// ALARME é transitório e não é persistido
// ============================================================
void salvarEstado() {
    Estado paraGravar = (estadoAtual == ALARME) ? ARMADO : estadoAtual;
    prefs.begin("galpao", false);
    prefs.putInt("estado", (int)paraGravar);
    prefs.putBool("servo", servoAtivo);
    prefs.end();
    Serial.printf("[NVS] Estado salvo: %d\n", (int)paraGravar);
}

// ============================================================
// Transição de estado FSM
//   persistir = true  → grava no NVS (comandos remotos)
//   persistir = false → não grava (alarme local, transitório)
// ============================================================
void transicionarEstado(Estado novoEstado, bool persistir) {
    if (estadoAtual == novoEstado) return;
    estadoAtual    = novoEstado;
    statusPendente = true;      // taskMQTT publicará fora do callback
    if (persistir) salvarEstado();
}

// ============================================================
// Callback MQTT — executa dentro do contexto de taskMQTT
// NÃO toma xMqttMutex (já está tomado por mqttClient.loop())
// ============================================================
void mqttCallback(char* topic, byte* payload, unsigned int length) {
    char msg[64];
    unsigned int len = min(length, (unsigned int)63);
    memcpy(msg, payload, len);
    msg[len] = '\0';

    String topicStr = String(topic);
    String msgStr   = String(msg);

    Serial.printf("[MQTT] Recebido [%s]: %s\n", topic, msg);

    if (topicStr == TOPIC_CMD_ARMAR) {
        if (msgStr == "ARMAR") {
            transicionarEstado(ARMADO, true);
        } else if (msgStr == "DESARMAR") {
            // Desliga alarme e retorna ao modo desarmado
            digitalWrite(PIN_BUZZER, LOW);
            digitalWrite(PIN_LED,    LOW);
            transicionarEstado(DESARMADO, true);
        }
    } else if (topicStr == TOPIC_CMD_SERVO) {
        servoAtivo = (msgStr == "ON");
        salvarEstado();
    } else if (topicStr == TOPIC_CMD_BUZZER) {
        // Controle manual do buzzer (independente da FSM)
        digitalWrite(PIN_BUZZER, msgStr == "ON" ? HIGH : LOW);
    } else if (topicStr == TOPIC_CMD_CONFIG) {
        // Reservado para configurações futuras (ex: limiar LDR, timeout de alarme)
        Serial.printf("[CONFIG] Configuração recebida: %s\n", msg);
    }
}

// ============================================================
// Task MQTT — mantém conexão e processa mensagens
// Publica status pendente após mqttClient.loop() retornar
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

            // Publica status pendente (originado no callback ou na taskSensores)
            if (statusPendente) {
                const char* label;
                switch (estadoAtual) {
                    case ARMADO:  label = "ARMADO";    break;
                    case ALARME:  label = "ALARME";    break;
                    default:      label = "DESARMADO"; break;
                }
                mqttClient.publish(TOPIC_STATUS, label, true);
                statusPendente = false;
                Serial.printf("[FSM] Status publicado (async): %s\n", label);
            }

            xSemaphoreGive(xMqttMutex);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ============================================================
// Task Sensores — PIR, LDR, DHT22 (a cada 2 s)
// Lê sensores em qualquer estado; lógica de alarme só em ARMADO
// ============================================================
void taskSensores(void* pvParameters) {
    char buffer[16];

    for (;;) {
        // --- Temperatura (DHT22) ---
        TempAndHumidity data = dht.getTempAndHumidity();
        if (!isnan(data.temperature)) {
            snprintf(buffer, sizeof(buffer), "%.1f", data.temperature);
            if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                mqttClient.publish(TOPIC_TEMPERATURA, buffer);
                xSemaphoreGive(xMqttMutex);
            }
            // Serial.printf("[Sensor] Temperatura: %s°C\n", buffer);
        } else {
            // Serial.println("[Sensor] DHT: leitura inválida");
        }

        // --- Presença (PIR) ---
        int pir = digitalRead(PIN_PIR);
        if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
            mqttClient.publish(TOPIC_PRESENCA, pir ? "1" : "0");
            xSemaphoreGive(xMqttMutex);
        }

        // --- Luminosidade (LDR) ---
        int ldr = analogRead(PIN_LDR);
        snprintf(buffer, sizeof(buffer), "%d", ldr);
        if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
            mqttClient.publish(TOPIC_LUMINOSIDADE, buffer);
            xSemaphoreGive(xMqttMutex);
        }

        Serial.printf("[Sensor] PIR: %d | LDR: %d\n", pir, ldr);

        // --- Lógica de alarme — apenas no estado ARMADO ---
        if (estadoAtual == ARMADO && pir) {
            Serial.println("[ALARME] Invasão detectada!");
            transicionarEstado(ALARME);  // transitório, não persiste

            if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                mqttClient.publish(TOPIC_ALARME, "INVASAO_DETECTADA");
                xSemaphoreGive(xMqttMutex);
            }
        }

        // --- Saídas locais (autonomia: funcionam sem broker) ---
        if (estadoAtual == ALARME) {
            digitalWrite(PIN_LED, HIGH);
            digitalWrite(PIN_BUZZER, HIGH);
            vTaskDelay(pdMS_TO_TICKS(500));
            digitalWrite(PIN_BUZZER, LOW);
        } else {
            digitalWrite(PIN_LED,    LOW);
            digitalWrite(PIN_BUZZER, LOW);
        }

        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

// ============================================================
// Task Ultrassônico — HC-SR04 (a cada 1 s)
// ============================================================
float medirDistancia() {
    digitalWrite(PIN_TRIG, LOW);
    delayMicroseconds(2);
    digitalWrite(PIN_TRIG, HIGH);
    delayMicroseconds(10);
    digitalWrite(PIN_TRIG, LOW);

    long duracao = pulseIn(PIN_ECHO, HIGH, 30000UL);  // timeout 30 ms ≈ 510 cm
    if (duracao == 0) return -1.0f;
    return duracao * 0.034f / 2.0f;
}

void taskUltrassonico(void* pvParameters) {
    char buffer[10];

    for (;;) {
        float dist = medirDistancia();
        if (dist > 0) {
            snprintf(buffer, sizeof(buffer), "%.1f", dist);
            if (xSemaphoreTake(xMqttMutex, pdMS_TO_TICKS(200))) {
                mqttClient.publish(TOPIC_ULTRASSOM, buffer);
                xSemaphoreGive(xMqttMutex);
            }
            // Serial.printf("[Sensor] Distância: %s cm\n", buffer);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// ============================================================
// Task Servo — varre 0°→180°→0° quando ativo
// ============================================================
void taskServomotor(void* pvParameters) {
    int angulo  = 90;
    int direcao = 1;  // +1 = crescendo, -1 = decrescendo

    for (;;) {
        if (servoAtivo) {
            servo.write(angulo);
            angulo += 5 * direcao;
            if (angulo >= 180) { angulo = 180; direcao = -1; }
            if (angulo <= 0)   { angulo = 0;   direcao =  1; }
            vTaskDelay(pdMS_TO_TICKS(50));  // ~2 s por varredura completa
        } else {
            servo.write(90);  // posição neutra quando inativo
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}
