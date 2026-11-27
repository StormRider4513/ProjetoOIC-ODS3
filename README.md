# Monitor IoT de Qualidade do Ambiente para Idosos (ODS 3)

Protótipo de sistema embarcado IoT desenvolvido para monitorar continuamente temperatura, umidade relativa e qualidade do ar em ambientes frequentados por pessoas idosas, com sinalização local (visual e sonora) e telemetria/controle remoto via protocolo MQTT.

## 1. Arquitetura e Funcionamento
O sistema opera em três camadas:
- **Percepção:** Leitura periódica (a cada 2,5 s) do sensor DHT22 e da entrada analógica (ADC1). O firmware classifica os parâmetros em três níveis (*Normal*, *Atenção* e *Alerta*) com histerese para evitar oscilações.
- **Rede:** Microcontrolador ESP32 conectado via Wi-Fi atuando como cliente MQTT (`PubSubClient`) sobre TCP/IP.
- **Aplicação:** Broker Eclipse Mosquitto (`test.mosquitto.org:1883`) para distribuição de telemetria em JSON, alertas imediatos, status retido (*Last Will*) e recebimento de comandos remotos.

## 2. Hardware Utilizado
- **Microcontrolador:** ESP32 DevKit V1 / DevKitC (ESP32-WROOM-32, 3,3 V, ADC 12 bits)
- **Sensores:**
  - **DHT22 (AM2302):** Temperatura e umidade relativa (GPIO 4, barramento digital *single-wire*).
  - **Entrada Analógica (MQ-2 / Potenciômetro na simulação Wokwi):** Qualidade relativa do ar (GPIO 34 / ADC1). *Nota: Na versão física com módulo MQ-2/MQ-135 alimentado em 5 V, utiliza-se divisor resistivo (10 kΩ / 20 kΩ) para limitar a tensão a 3,3 V.*
- **Atuadores:**
  - **LED Verde (GPIO 25) + Resistor 220 Ω:** Nível Normal.
  - **LED Amarelo (GPIO 26) + Resistor 220 Ω:** Nível Atenção.
  - **LED Vermelho (GPIO 27) + Resistor 220 Ω:** Nível Alerta.
  - **Buzzer (GPIO 13):** Alarme sonoro intermitente de 2 kHz (500 ms) no nível Alerta. *Na montagem física, recomenda-se acionamento via transistor NPN (BC548) com resistor de base de 1 kΩ.*

## 3. Tópicos e Protocolo MQTT
- `idosos/sala01/telemetria` *(Publica, QoS 0)*: JSON com temperatura, umidade, índice analógico e nível geral a cada 10 s.
- `idosos/sala01/alerta` *(Publica, QoS 0)*: JSON com nível e causa da ocorrência a cada mudança de estado.
- `idosos/sala01/status` *(Publica, QoS 0 retido / Last Will QoS 1)*: `"online"` ao conectar e `"offline"` em queda inesperada.
- `idosos/sala01/comando` *(Assina, QoS 1)*: Aceita `silenciar`, `reativar`, `teste:verde`, `teste:amarelo`, `teste:vermelho`, `teste:buzzer` e `teste:wifi`.
- `idosos/sala01/ack` *(Publica, QoS 0)*: Confirmação de execução do comando remoto com *timestamp* em ms.

## 4. Como Reproduzir (Simulação Wokwi)
1. Acesse [wokwi.com](https://wokwi.com/) e crie um novo projeto **ESP32**.
2. Substitua o conteúdo de `sketch.ino` e `diagram.json` pelos arquivos deste repositório.
3. Adicione as bibliotecas `PubSubClient` e `DHT sensor library` no *Library Manager* do Wokwi.
4. Inicie a simulação e conecte um cliente MQTT ao broker `test.mosquitto.org` (porta `1883` TCP ou `8081` WSS) assinando o tópico `idosos/sala01/#`.
