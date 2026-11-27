/*
  Monitor IoT de Qualidade do Ambiente para Idosos
  ESP32 + DHT22 + MQ-2 + 3 LEDs + buzzer + MQTT
*/

#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>

// 1 = Wokwi (buzzer via tone), 0 = hardware real (buzzer ativo via transistor)
#define SIMULACAO_WOKWI 1

// ---------- Pinos ----------
const int PIN_DHT      = 4;
const int PIN_MQ2      = 34;  // Saída AO do MQ-2
const int LED_VERDE    = 25;
const int LED_AMARELO  = 26;
const int LED_VERMELHO = 27;
const int BUZZER       = 13;

// ---------- Faixas de referência ----------
const float TEMP_MIN = 20.0, TEMP_MAX = 24.0;
const float UMID_MIN = 40.0, UMID_MAX = 50.0;

const float TEMP_MARGEM_ALERTA = 4.0;
const float UMID_MARGEM_ALERTA = 15.0;

// ---------- Qualidade do ar (ADC de 0 a 4095) ----------
const int AR_LIMPO   = 1000;
const int AR_ATENCAO = AR_LIMPO + 800;   // 1800
const int AR_ALERTA  = AR_LIMPO + 1800;  // 2800

// ---------- Histerese ----------
const float TEMP_HIST = 0.5;
const float UMID_HIST = 2.0;
const int AR_HIST = 100;

// ---------- Tempos ----------
const unsigned long INTERVALO_LEITURA    = 2500;
const unsigned long INTERVALO_TELEMETRIA = 10000;
const unsigned long INTERVALO_BUZZER     = 500;
const unsigned long TENTATIVA_WIFI       = 10000;
const unsigned long TENTATIVA_MQTT       = 5000;

// ---------- Wi-Fi e MQTT ----------
const char* WIFI_SSID     = "Wokwi-GUEST";
const char* WIFI_PASSWORD = "";
const char* MQTT_BROKER   = "test.mosquitto.org";
const int MQTT_PORT       = 1883;

#define BASE_TOPICO "idosos/sala01"

const char* TOPICO_TELEMETRIA = BASE_TOPICO "/telemetria";
const char* TOPICO_ALERTA     = BASE_TOPICO "/alerta";
const char* TOPICO_STATUS     = BASE_TOPICO "/status";
const char* TOPICO_COMANDO    = BASE_TOPICO "/comando";
const char* TOPICO_ACK        = BASE_TOPICO "/ack";

WiFiClient espClient;
PubSubClient mqtt(espClient);
DHT dht(PIN_DHT, DHT22);

// ---------- Estado ----------
enum Nivel {
  NIVEL_NORMAL = 0,
  NIVEL_ATENCAO = 1,
  NIVEL_ALERTA = 2
};

Nivel nivelTemp = NIVEL_NORMAL;
Nivel nivelUmid = NIVEL_NORMAL;
Nivel nivelAr = NIVEL_NORMAL;
Nivel nivelAtual = NIVEL_NORMAL;

float ultimaTemp = 0;
float ultimaUmid = 0;

int ultimoAr = 0;

bool temLeitura = false;
bool silenciado = false;
bool buzzerLigado = false;
bool alertaPendente = false;

String causaAtual = "nenhuma";

unsigned long tLeitura = 0;
unsigned long tTelemetria = 0;
unsigned long tBuzzer = 0;
unsigned long tWiFi = 0;
unsigned long tMQTT = 0;

bool wifiEstavaConectado = false;

// ---------- Teste de atuadores por comando ----------
int testeAtuador = 0;
unsigned long tTeste = 0;
const unsigned long DURACAO_TESTE = 1000;

// ---------- Medição de latência por eco ----------
unsigned long tPubTelemetria = 0;
unsigned long tPubAlerta = 0;

bool aguardaEcoTelemetria = false;
bool aguardaEcoAlerta = false;

String causaEco = "";

// ====================================================
// Utilidades
// ====================================================

const char* nomeNivel(Nivel n) {
  switch (n) {
    case NIVEL_NORMAL:  return "NORMAL";
    case NIVEL_ATENCAO: return "ATENÇÃO";
    case NIVEL_ALERTA:  return "ALERTA";
  }

  return "?";
}

Nivel classificaFaixa(
  float v,
  float mn,
  float mx,
  float margem,
  float h,
  Nivel ant
) {
  float hAt = (ant >= NIVEL_ATENCAO) ? h : 0;
  float hAl = (ant >= NIVEL_ALERTA) ? h : 0;

  if (v < mn - margem + hAl || v > mx + margem - hAl) {
    return NIVEL_ALERTA;
  }

  if (v < mn + hAt || v > mx - hAt) {
    return NIVEL_ATENCAO;
  }

  return NIVEL_NORMAL;
}

Nivel classificaLimite(
  int v,
  int limAtencao,
  int limAlerta,
  int h,
  Nivel ant
) {
  int hAt = (ant >= NIVEL_ATENCAO) ? h : 0;
  int hAl = (ant >= NIVEL_ALERTA) ? h : 0;

  if (v >= limAlerta - hAl) {
    return NIVEL_ALERTA;
  }

  if (v >= limAtencao - hAt) {
    return NIVEL_ATENCAO;
  }

  return NIVEL_NORMAL;
}

// ====================================================
// Atuadores
// ====================================================

void setBuzzer(bool ligar) {
  buzzerLigado = ligar;

#if SIMULACAO_WOKWI
  if (ligar) {
    tone(BUZZER, 2000);
  } else {
    noTone(BUZZER);
  }
#else
  digitalWrite(BUZZER, ligar ? HIGH : LOW);
#endif
}

void atualizarLEDs() {
  if (testeAtuador >= 1 && testeAtuador <= 3) {
    return;
  }

  digitalWrite(LED_VERDE, nivelAtual == NIVEL_NORMAL);
  digitalWrite(LED_AMARELO, nivelAtual == NIVEL_ATENCAO);
  digitalWrite(LED_VERMELHO, nivelAtual == NIVEL_ALERTA);
}

void atualizarBuzzer() {
  if (testeAtuador == 4) {
    return;
  }

  bool deveSoar = (nivelAtual == NIVEL_ALERTA) && !silenciado;

  if (!deveSoar) {
    if (buzzerLigado) {
      setBuzzer(false);
    }
    return;
  }

  if (millis() - tBuzzer >= INTERVALO_BUZZER) {
    tBuzzer = millis();
    setBuzzer(!buzzerLigado);
  }
}

// ====================================================
// MQTT
// ====================================================

bool iniciarTeste(const String& alvo) {
  int t = 0;

  if (alvo == "verde") {
    t = 1;
  } else if (alvo == "amarelo") {
    t = 2;
  } else if (alvo == "vermelho") {
    t = 3;
  } else if (alvo == "buzzer") {
    t = 4;
  }

  if (t == 0) {
    return false;
  }

  testeAtuador = t;
  tTeste = millis();

  if (t <= 3) {
    digitalWrite(LED_VERDE, t == 1);
    digitalWrite(LED_AMARELO, t == 2);
    digitalWrite(LED_VERMELHO, t == 3);
  } else {
    setBuzzer(true);
  }

  return true;
}

void finalizarTeste() {
  if (testeAtuador == 0 || millis() - tTeste < DURACAO_TESTE) {
    return;
  }

  int t = testeAtuador;
  testeAtuador = 0;

  if (t == 4) {
    setBuzzer(false);
  }

  atualizarLEDs();
}

void publicarAck(const String& comando) {
  if (!mqtt.connected()) {
    return;
  }

  char payload[120];

  snprintf(
    payload,
    sizeof(payload),
    "{\"comando\":\"%s\",\"t_ms\":%lu}",
    comando.c_str(),
    millis()
  );

  mqtt.publish(TOPICO_ACK, payload);
}

void callbackMQTT(char* topic, byte* payload, unsigned int len) {
  unsigned long agora = millis();

  if (strcmp(topic, TOPICO_TELEMETRIA) == 0) {
    if (aguardaEcoTelemetria) {
      aguardaEcoTelemetria = false;
      unsigned long rtt = agora - tPubTelemetria;

      Serial.printf(
        "[MEDICAO] telemetria -> broker: %.1f ms (ida e volta: %lu ms)\n",
        rtt / 2.0,
        rtt
      );
    }
    return;
  }

  if (strcmp(topic, TOPICO_ALERTA) == 0) {
    if (aguardaEcoAlerta) {
      aguardaEcoAlerta = false;
      unsigned long rtt = agora - tPubAlerta;

      Serial.printf(
        "[MEDICAO] alerta (causa: %s) -> broker: %.1f ms (ida e volta: %lu ms)\n",
        causaEco.c_str(),
        rtt / 2.0,
        rtt
      );
    }
    return;
  }

  String msg;

  for (unsigned int i = 0; i < len; i++) {
    msg += (char)payload[i];
  }

  msg.trim();
  msg.toLowerCase();

  Serial.printf("Comando recebido em %s: %s\n", topic, msg.c_str());

  if (msg == "silenciar") {
    silenciado = true;
    setBuzzer(false);
    Serial.println("Buzzer silenciado por comando remoto.");
    publicarAck(msg);

  } else if (msg == "reativar") {
    silenciado = false;
    Serial.println("Buzzer reativado por comando remoto.");
    publicarAck(msg);

  } else if (msg == "teste:wifi") {
    publicarAck(msg);
    Serial.println("Derrubando o Wi-Fi para testar a reconexao automatica...");
    WiFi.disconnect();

  } else if (msg.startsWith("teste:")) {
    if (iniciarTeste(msg.substring(6))) {
      Serial.printf("Teste do atuador: %s\n", msg.substring(6).c_str());
      publicarAck(msg);
    } else {
      Serial.println("Comando de teste desconhecido.");
    }

  } else {
    Serial.println("Comando desconhecido.");
  }
}

void conectarMQTT() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) {
    return;
  }

  if (millis() - tMQTT < TENTATIVA_MQTT) {
    return;
  }

  tMQTT = millis();

  String clientId = "esp32-sala01-" + String((uint32_t)ESP.getEfuseMac(), HEX);

  Serial.print("Conectando ao MQTT...");

  if (mqtt.connect(
        clientId.c_str(),
        NULL,
        NULL,
        TOPICO_STATUS,
        1,
        true,
        "offline"
      )) {

    Serial.println(" conectado!");
    mqtt.publish(TOPICO_STATUS, "online", true);
    mqtt.subscribe(TOPICO_COMANDO, 1);
    mqtt.subscribe(TOPICO_TELEMETRIA);
    mqtt.subscribe(TOPICO_ALERTA);

  } else {
    Serial.printf(
      " falhou (codigo %d). Nova tentativa em %lu s.\n",
      mqtt.state(),
      TENTATIVA_MQTT / 1000
    );
  }
}

void publicarTelemetria() {
  if (!mqtt.connected() || !temLeitura) {
    return;
  }

  char payload[160];

  snprintf(
    payload,
    sizeof(payload),
    "{\"temperatura\":%.1f,\"umidade\":%.1f,\"indice_ar\":%d,\"nivel\":\"%s\"}",
    ultimaTemp,
    ultimaUmid,
    ultimoAr,
    nomeNivel(nivelAtual)
  );

  tPubTelemetria = millis();
  aguardaEcoTelemetria = true;

  if (mqtt.publish(TOPICO_TELEMETRIA, payload)) {
    Serial.printf("MQTT telemetria: %s\n", payload);
  } else {
    aguardaEcoTelemetria = false;
    Serial.println("Falha ao publicar telemetria.");
  }
}

void publicarAlerta() {
  if (!mqtt.connected()) {
    return;
  }

  char payload[160];

  snprintf(
    payload,
    sizeof(payload),
    "{\"nivel\":\"%s\",\"causa\":\"%s\"}",
    nomeNivel(nivelAtual),
    causaAtual.c_str()
  );

  tPubAlerta = millis();
  causaEco = causaAtual;
  aguardaEcoAlerta = true;

  if (mqtt.publish(TOPICO_ALERTA, payload)) {
    Serial.printf("MQTT alerta: %s\n", payload);
    alertaPendente = false;
  } else {
    aguardaEcoAlerta = false;
    Serial.println("Falha ao publicar alerta (sera reenviado).");
  }
}

// ====================================================
// Rede
// ====================================================

void gerenciarWiFi() {
  wl_status_t estado = WiFi.status();

  if (estado == WL_CONNECTED) {
    if (!wifiEstavaConectado) {
      Serial.print("Wi-Fi conectado! IP: ");
      Serial.println(WiFi.localIP());
    }

    wifiEstavaConectado = true;
    return;
  }

  if (wifiEstavaConectado) {
    Serial.println("Wi-Fi perdido. Tentando reconectar...");
    wifiEstavaConectado = false;
  }

  if (millis() - tWiFi >= TENTATIVA_WIFI) {
    tWiFi = millis();

    Serial.print("Tentando conectar ao Wi-Fi. Status: ");
    Serial.println((int)estado);

    WiFi.begin(WIFI_SSID, WIFI_PASSWORD, 6);
  }
}

// ====================================================
// Leitura e classificação
// ====================================================

void lerEClassificar() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (isnan(t) || isnan(h)) {
    Serial.println("Erro na leitura do DHT22.");
    return;
  }

  ultimaTemp = t;
  ultimaUmid = h;
  ultimoAr = analogRead(PIN_MQ2);
  temLeitura = true;

  nivelTemp = classificaFaixa(
    ultimaTemp,
    TEMP_MIN,
    TEMP_MAX,
    TEMP_MARGEM_ALERTA,
    TEMP_HIST,
    nivelTemp
  );

  nivelUmid = classificaFaixa(
    ultimaUmid,
    UMID_MIN,
    UMID_MAX,
    UMID_MARGEM_ALERTA,
    UMID_HIST,
    nivelUmid
  );

  nivelAr = classificaLimite(
    ultimoAr,
    AR_ATENCAO,
    AR_ALERTA,
    AR_HIST,
    nivelAr
  );

  Nivel novo = NIVEL_NORMAL;

  if (nivelTemp > novo) novo = nivelTemp;
  if (nivelUmid > novo) novo = nivelUmid;
  if (nivelAr > novo) novo = nivelAr;

  String causa = "";

  if (novo != NIVEL_NORMAL) {
    if (nivelTemp == novo) causa += "temperatura ";
    if (nivelUmid == novo) causa += "umidade ";
    if (nivelAr == novo) causa += "qualidade do ar ";

    causa.trim();
    causa.replace(" qualidade", ", qualidade");
    causa.replace("temperatura umidade", "temperatura, umidade");
  } else {
    causa = "nenhuma";
  }

  if (novo != nivelAtual) {
    Serial.printf(
      ">>> Mudanca de nivel: %s -> %s (%s)\n",
      nomeNivel(nivelAtual),
      nomeNivel(novo),
      causa.c_str()
    );

    nivelAtual = novo;
    causaAtual = causa;
    alertaPendente = true;

    if (nivelAtual != NIVEL_ALERTA) {
      silenciado = false;
    }
  }

  atualizarLEDs();

  Serial.println("\n------ LEITURA AMBIENTAL ------");
  Serial.printf("Temperatura: %.1f C (%s)\n", ultimaTemp, nomeNivel(nivelTemp));
  Serial.printf("Umidade:     %.1f %% (%s)\n", ultimaUmid, nomeNivel(nivelUmid));
  Serial.printf("MQ-2 (ADC):  %d (%s)\n", ultimoAr, nomeNivel(nivelAr));
  Serial.printf(
    "Nivel geral: %s%s\n",
    nomeNivel(nivelAtual),
    (nivelAtual == NIVEL_ALERTA && silenciado) ? " [buzzer silenciado]" : ""
  );
  Serial.println("-------------------------------");
}

// ====================================================
// Setup e loop
// ====================================================

void setup() {
  Serial.begin(115200);

  pinMode(LED_VERDE, OUTPUT);
  pinMode(LED_AMARELO, OUTPUT);
  pinMode(LED_VERMELHO, OUTPUT);
  pinMode(BUZZER, OUTPUT);
  pinMode(PIN_MQ2, INPUT);

  digitalWrite(LED_VERDE, LOW);
  digitalWrite(LED_AMARELO, LOW);
  digitalWrite(LED_VERMELHO, LOW);

  setBuzzer(false);

  analogReadResolution(12);
  dht.begin();

  Serial.println("\nMonitor IoT de qualidade do ambiente para idosos");
  Serial.println("Inicializando...");

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(callbackMQTT);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);

  Serial.println("Iniciando Wi-Fi...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD, 6);
  tWiFi = millis();

  tLeitura = millis() - INTERVALO_LEITURA + 2000;
}

void loop() {
  gerenciarWiFi();
  conectarMQTT();
  mqtt.loop();

  if (millis() - tLeitura >= INTERVALO_LEITURA) {
    tLeitura = millis();
    lerEClassificar();
  }

  finalizarTeste();
  atualizarBuzzer();

  if (alertaPendente) {
    publicarAlerta();
  }

  if (millis() - tTelemetria >= INTERVALO_TELEMETRIA) {
    tTelemetria = millis();
    publicarTelemetria();
  }
}
