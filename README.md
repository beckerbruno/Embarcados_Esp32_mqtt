# T2 MQTT — Sistema de Monitoramento de Invasão

Sistema de monitoramento em tempo real para ambiente fechado (mini galpão), composto por firmware ESP32 e supervisório desktop. O ESP32 lê sensores (PIR, LDR, DHT22, HC-SR04) e publica os dados via MQTT. O supervisório (Electron) exibe os dados em gráficos, permite armar/desarmar o sistema e controlar o servo-motor.

---

## Estrutura

```
T2_MQTT/
├── T2_mqtt/              # Firmware ESP32 (PlatformIO)
└── electron-quick-start/ # Supervisório desktop (Electron + Node.js)
```

---

## 1. Firmware ESP32 — `T2_mqtt/`

**Pré-requisitos:** [VS Code](https://code.visualstudio.com/) + extensão [PlatformIO](https://platformio.org/)

**Antes de gravar**, edite as credenciais em [T2_mqtt/src/main.cpp](T2_mqtt/src/main.cpp):

```cpp
const char* WIFI_SSID     = "SUA_REDE";
const char* WIFI_PASSWORD = "SUA_SENHA";
const char* MQTT_BROKER   = "broker.hivemq.com"; // ou outro broker público
```

**Compilar e gravar:**

```bash
# Via terminal PlatformIO
cd T2_mqtt
pio run --target upload

# Ou use os botões Upload / Monitor na barra inferior do VS Code
```

**Monitor serial** (115200 baud):

```bash
pio device monitor
```

### Tópicos MQTT

| Direção | Tópico | Conteúdo |
|---|---|---|
| Publish | `galpao1/temperatura` | Temperatura °C (ex: `23.5`) |
| Publish | `galpao1/presenca` | `1` = detectado, `0` = livre |
| Publish | `galpao1/luminosidade` | Valor ADC (0–4095) |
| Publish | `galpao1/ultrassom` | Distância em cm (ex: `42.3`) |
| Publish | `galpao1/status` | `DESARMADO` / `ARMADO` / `ALARME` |
| Publish | `galpao1/alarme` | `INVASAO_DETECTADA` |
| Subscribe | `galpao1/comando/armar` | `ARMAR` ou `DESARMAR` |
| Subscribe | `galpao1/comando/servo` | `ON` ou `OFF` |
| Subscribe | `galpao1/comando/buzzer` | `ON` ou `OFF` |
| Subscribe | `galpao1/comando/config` | Reservado |

### Estados (FSM)

- **DESARMADO** — sensores monitorados e publicados, sem lógica de alarme
- **ARMADO** — PIR ativo dispara transição para ALARME
- **ALARME** — LED aceso, buzzer bipa, publica `galpao1/alarme`; volta ao normal com comando `DESARMAR`

O último estado (ARMADO/DESARMADO) é salvo na memória flash (NVS) e restaurado após reset.

---

## 2. Supervisório Desktop — `electron-quick-start/`

**Pré-requisitos:** [Node.js](https://nodejs.org/) v18+

**Instalar dependências (apenas na primeira vez):**

```bash
cd electron-quick-start
npm install
```

**Executar:**

```bash
npm start
```

O supervisório abre uma janela desktop com:
- Gráfico radar da varredura ultrassônica
- Gráfico linear das últimas 30 temperaturas
- Painel de sensores (PIR, LDR)
- Botões: Conectar/Desconectar, Monitorar, Servo ON/OFF, Log Temp, Ajuda, Fechar

---

## Fluxo resumido

```
ESP32 ──[Wi-Fi]──► broker.hivemq.com ──[MQTT]──► Supervisório Electron
                         ▲
                         └──[MQTT]──── Comandos do Supervisório
```
