#include <WiFi.h>
#include <PubSubClient.h>   // instale: Ferramentas > Gerenciar Bibliotecas > "PubSubClient" (Nick O'Leary)

// ===== Pinos (conforme o mapa) =====
#define SENSOR_PIN 34   // AO do sensor (IO34: le com o Wi-Fi ligado)
#define RELE_PIN   5    // IN1 do modulo rele duplo
#define BOMBA_PIN  21   // IN1 do L298N (PWM)

// O modulo rele duplo liga com LOW
#define RELE_LIGA    LOW
#define RELE_DESLIGA HIGH

// ===== Calibracao do sensor =====
// Use os valores da "Leitura bruta" do Monitor Serial
const int LEITURA_SECO    = 4095;  // sensor no ar / terra seca
const int LEITURA_MOLHADO = 2200;  // sensor na agua (troque pelo seu numero)

// A bomba liga abaixo do nivel minimo e so desliga em nivel minimo + HISTERESE
const int HISTERESE = 5;

// ===== Wi-Fi =====
const char* ssid     = "Larissa";   // troque pelo nome do hotspot
const char* password = "Larissa1234";  // troque pela senha

// ===== MQTT =====
const char* MQTT_BROKER = "broker.hivemq.com";  // broker publico da HiveMQ
const int   MQTT_PORTA  = 1883;

// O broker e publico e compartilhado com o mundo todo.
// Troque por um nome so seu, sem espacos e sem acentos.
#define TOPICO_BASE "monitorumidade/viviane2026"

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

int umidade = 0;
int leituraBruta = 0;
int nivelMinimo = 30;
int potencia = 180;      // forca da bomba: 0 a 255
bool bombaLigada = false;
bool modoManual = false;

unsigned long ultimaLeitura = 0;
unsigned long ultimaTentativaMqtt = 0;
const unsigned long intervaloLeitura = 1000; // 1 segundo

// Liga ou desliga rele e L298N juntos
void acionarBomba(bool ligar) {
  bombaLigada = ligar;
  digitalWrite(RELE_PIN, ligar ? RELE_LIGA : RELE_DESLIGA);
  analogWrite(BOMBA_PIN, ligar ? potencia : 0);
}

// Publica em TOPICO_BASE/<subtopico>
void publicar(const char* subtopico, String valor) {
  String topico = String(TOPICO_BASE) + "/" + subtopico;
  mqtt.publish(topico.c_str(), valor.c_str(), true);  // true = retido
}

void publicarEstado() {
  publicar("bomba", bombaLigada ? "LIGADA" : "DESLIGADA");
  publicar("modo", modoManual ? "manual" : "automatico");
  publicar("nivel", String(nivelMinimo));
  publicar("potencia", String(potencia));
}

// Chamado quando chega um comando em TOPICO_BASE/cmd/...
void aoReceberMensagem(char* topico, byte* payload, unsigned int tamanho) {
  String msg = "";
  for (unsigned int i = 0; i < tamanho; i++) {
    msg += (char)payload[i];
  }
  msg.trim();
  msg.toLowerCase();

  String t = String(topico);
  String cmd = String(TOPICO_BASE) + "/cmd/";

  Serial.print("Comando recebido: ");
  Serial.print(t);
  Serial.print(" = ");
  Serial.println(msg);

  if (t == cmd + "nivel") {
    nivelMinimo = constrain(msg.toInt(), 0, 100);
  } else if (t == cmd + "potencia") {
    potencia = constrain(msg.toInt(), 0, 255);
    if (bombaLigada) {
      analogWrite(BOMBA_PIN, potencia);  // aplica na hora se estiver ligada
    }
  } else if (t == cmd + "modo") {
    modoManual = (msg == "manual");
  } else if (t == cmd + "bomba") {
    // Comandar a bomba passa para o modo manual,
    // senao o modo automatico desfaria a acao no segundo seguinte.
    modoManual = true;
    if (msg == "ligar" || msg == "on" || msg == "1") {
      acionarBomba(true);
    } else if (msg == "desligar" || msg == "off" || msg == "0") {
      acionarBomba(false);
    } else if (msg == "alternar") {
      acionarBomba(!bombaLigada);
    }
  }

  publicarEstado();
}

void conectarWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  Serial.print("Conectando ao Wi-Fi ");
  Serial.print(ssid);

  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    if (millis() - inicio > 15000) {
      Serial.println();
      if (WiFi.status() == WL_NO_SSID_AVAIL) {
        Serial.println("Rede NAO ENCONTRADA (nome errado, longe ou rede 5 GHz). Tentando de novo...");
      } else {
        Serial.println("Nao conectou (senha errada?). Tentando de novo...");
      }
      WiFi.disconnect();
      WiFi.begin(ssid, password);
      inicio = millis();
    }
  }
  Serial.println("\nWi-Fi conectado! IP: " + WiFi.localIP().toString());
}

bool conectarMqtt() {
  String id = "esp32-umidade-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  String topicoStatus = String(TOPICO_BASE) + "/status";

  Serial.print("Conectando ao broker MQTT... ");
  // Se a ESP32 cair, o broker publica "offline" sozinho (last will)
  if (mqtt.connect(id.c_str(), topicoStatus.c_str(), 1, true, "offline")) {
    Serial.println("conectado!");
    mqtt.publish(topicoStatus.c_str(), "online", true);

    String topicoCmd = String(TOPICO_BASE) + "/cmd/#";
    mqtt.subscribe(topicoCmd.c_str());

    publicarEstado();
    return true;
  }

  Serial.print("falhou (codigo ");
  Serial.print(mqtt.state());
  Serial.println("). Tentando de novo em 5 s.");
  return false;
}

void setup() {
  // Rele: define o nivel antes de virar saida, para nao dar um clique ao ligar
  digitalWrite(RELE_PIN, RELE_DESLIGA);
  pinMode(RELE_PIN, OUTPUT);
  pinMode(BOMBA_PIN, OUTPUT);
  acionarBomba(false);

  Serial.begin(115200);

  conectarWiFi();
  WiFi.setAutoReconnect(true);

  mqtt.setServer(MQTT_BROKER, MQTT_PORTA);
  mqtt.setCallback(aoReceberMensagem);
}

void loop() {
  // Mantem a conexao com o broker (tenta reconectar a cada 5 s se cair)
  if (!mqtt.connected()) {
    if (millis() - ultimaTentativaMqtt > 5000) {
      ultimaTentativaMqtt = millis();
      if (WiFi.status() == WL_CONNECTED) {
        conectarMqtt();
      }
    }
  } else {
    mqtt.loop();
  }

  // Leitura da umidade e controle automatico a cada 1 segundo.
  // Funciona mesmo se o broker estiver fora do ar.
  if (millis() - ultimaLeitura >= intervaloLeitura) {
    ultimaLeitura = millis();

    leituraBruta = analogRead(SENSOR_PIN);
    umidade = map(leituraBruta, LEITURA_SECO, LEITURA_MOLHADO, 0, 100);
    umidade = constrain(umidade, 0, 100);

    Serial.print("Leitura bruta: ");
    Serial.print(leituraBruta);
    Serial.print(" | Umidade: ");
    Serial.print(umidade);
    Serial.println(" %");

    if (!modoManual) {
      if (!bombaLigada && umidade < nivelMinimo) {
        acionarBomba(true);
        Serial.println("Bomba LIGADA (automatico)");
        publicarEstado();
      } else if (bombaLigada && umidade >= nivelMinimo + HISTERESE) {
        acionarBomba(false);
        Serial.println("Bomba DESLIGADA (automatico)");
        publicarEstado();
      }
    }

    if (mqtt.connected()) {
      publicar("umidade", String(umidade));
      publicar("bruta", String(leituraBruta));
    }
  }
}