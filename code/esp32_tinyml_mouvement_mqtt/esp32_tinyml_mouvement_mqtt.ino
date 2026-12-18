// ============================================================================
// ESP32 ACCELEROMETRE : modele Edge Impulse (jcachia-project-1) + MQTT
//
// Ce programme :
//   1. lit l'accelerometre MPU6050 (I2C) a 62,5 Hz, pendant une fenetre de 4 s
//   2. lance le modele Edge Impulse (3 classes : Geste normal / Geste repetitif / Repos)
//   3. AFFICHE le resultat dans le Serial Monitor
//   4. ENVOIE le resultat en MQTT (JSON) vers Node-RED
//
// Base : prototype du prof (lecture I2C directe du MPU6050, sans bibliotheque Adafruit)
//
// Cablage : VCC -> 3V3, GND -> GND, SDA -> IO21, SCL -> IO22, AD0 -> GND (adresse 0x68)
//
// Bibliotheques a installer :
//   - PubSubClient (Nick O'Leary)
//   - jcachia-project-1_inferencing (le .ZIP Edge Impulse : Croquis > Inclure une
//     bibliotheque > Ajouter la bibliotheque .ZIP)
//
// A MODIFIER : WIFI_SSID, WIFI_PASSWORD, MQTT_SERVER (IP du Raspberry Pi)
// ============================================================================

#include <Wire.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <jcachia-project-1_inferencing.h>

// ---------------------------------------------------------------------------
// WIFI / MQTT   >>> TODO : a modifier <<<
// ---------------------------------------------------------------------------
const char* WIFI_SSID     = "iot";
const char* WIFI_PASSWORD = "iotisis;";
const char* MQTT_SERVER   = "172.18.32.43";      // IP du Raspberry Pi
const int   MQTT_PORT     = 1883;

#define MQTT_CLIENT_ID  "ESP32_TinyML_Mouvement"   // doit etre different des autres cartes
#define DEVICE_NAME     "ESP32_Accelero"

// Topics publies
const char* TOPIC_JSON   = "esp32/tinyml/mouvement";  // resultat complet en JSON
const char* TOPIC_CLASSE = "esp32/tinyml/classe";     // juste le nom de la classe

// Confiance minimale pour considerer le resultat comme fiable
#define CONF_THRESHOLD  0.60f

WiFiClient espClient;
PubSubClient client(espClient);

// ---------------------------------------------------------------------------
// MATERIEL (MPU6050)
// ---------------------------------------------------------------------------
#define PIN_SDA       21
#define PIN_SCL       22
#define ACC_RANGE_G   8

// Le modele doit attendre exactement 3 valeurs par mesure (accX, accY, accZ)
static_assert(EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME == 3,
              "Le modele Edge Impulse doit utiliser 3 axes : accX, accY, accZ");

#define REG_CONFIG         0x1A
#define REG_ACCEL_CONFIG   0x1C
#define REG_ACCEL_CONFIG2  0x1D
#define REG_ACCEL_XOUT_H   0x3B
#define REG_PWR_MGMT_1     0x6B
#define REG_WHO_AM_I       0x75

const float G_TO_MS2 = 9.80665f;

static uint8_t mpu_addr = 0;
static float lsb_per_g = 4096.0f;

// Fenetre complete : 250 mesures x 3 axes = 750 valeurs
static float features_buffer[EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE];
static bool debug_nn = false;

// ---------------------------------------------------------------------------
// ACCES I2C AU CAPTEUR
// ---------------------------------------------------------------------------
bool write_reg(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(mpu_addr);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

bool read_regs(uint8_t reg, uint8_t *buf, size_t len) {
    Wire.beginTransmission(mpu_addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(mpu_addr, (uint8_t)len) != len) return false;
    for (size_t i = 0; i < len; i++) buf[i] = Wire.read();
    return true;
}

bool device_present(uint8_t addr) {
    Wire.beginTransmission(addr);
    return Wire.endTransmission() == 0;
}

bool mpu_init() {
    if (device_present(0x68))      mpu_addr = 0x68;
    else if (device_present(0x69)) mpu_addr = 0x69;
    else {
        Serial.println("[ERREUR] Aucun capteur en 0x68 ni en 0x69.");
        Serial.println("  Verifiez : VCC -> 3V3, GND -> GND, SCL -> IO22, SDA -> IO21.");
        return false;
    }

    uint8_t id = 0;
    if (!read_regs(REG_WHO_AM_I, &id, 1)) {
        Serial.println("[ERREUR] Le capteur ne repond pas a la lecture.");
        return false;
    }
    Serial.printf("[OK] Capteur trouve en 0x%02X (WHO_AM_I = 0x%02X)\n", mpu_addr, id);

    write_reg(REG_PWR_MGMT_1, 0x80);  // reinitialisation
    delay(100);
    write_reg(REG_PWR_MGMT_1, 0x01);  // reveil
    delay(50);

    uint8_t range_bits;
    switch (ACC_RANGE_G) {
        case 2:  range_bits = 0x00; lsb_per_g = 16384.0f; break;
        case 4:  range_bits = 0x08; lsb_per_g = 8192.0f;  break;
        case 16: range_bits = 0x18; lsb_per_g = 2048.0f;  break;
        default: range_bits = 0x10; lsb_per_g = 4096.0f;  break;  // 8 g
    }
    write_reg(REG_ACCEL_CONFIG, range_bits);
    write_reg(REG_CONFIG, 0x04);
    if (id != 0x68) write_reg(REG_ACCEL_CONFIG2, 0x04);
    delay(50);
    return true;
}

// Acceleration en m/s^2 (meme unite que le telephone utilise pour l'entrainement)
bool mpu_read_accel(float &ax, float &ay, float &az) {
    uint8_t b[6];
    if (!read_regs(REG_ACCEL_XOUT_H, b, 6)) return false;
    int16_t rx = (int16_t)((b[0] << 8) | b[1]);
    int16_t ry = (int16_t)((b[2] << 8) | b[3]);
    int16_t rz = (int16_t)((b[4] << 8) | b[5]);
    ax = rx / lsb_per_g * G_TO_MS2;
    ay = ry / lsb_per_g * G_TO_MS2;
    az = rz / lsb_per_g * G_TO_MS2;
    return true;
}

// ---------------------------------------------------------------------------
// WIFI + MQTT
// ---------------------------------------------------------------------------
void connectWiFiAtStart() {
    Serial.print("Connexion WiFi");
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
        delay(400);
        Serial.print(".");
    }
    if (WiFi.status() == WL_CONNECTED) {
        Serial.print(" connecte, IP : ");
        Serial.println(WiFi.localIP());
    } else {
        Serial.println(" echec (on continue, nouvelle tentative plus tard)");
    }
}

// Appelee entre deux fenetres : tente de se reconnecter si besoin (toutes les 5 s au plus)
void ensureConnections() {
    static unsigned long lastTry = 0;
    if (millis() - lastTry < 5000) return;

    if (WiFi.status() != WL_CONNECTED) {
        lastTry = millis();
        Serial.println("WiFi deconnecte, nouvelle tentative...");
        WiFi.reconnect();
        return;
    }

    if (!client.connected()) {
        lastTry = millis();
        Serial.print("Connexion MQTT...");
        if (client.connect(MQTT_CLIENT_ID)) {
            Serial.println(" connecte");
        } else {
            Serial.print(" echec, code ");
            Serial.println(client.state());
        }
    }
}

// ---------------------------------------------------------------------------
// SETUP
// ---------------------------------------------------------------------------
void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n[TinyML] Demarrage ESP32 accelerometre...");

    Wire.begin(PIN_SDA, PIN_SCL);
    Wire.setClock(400000);

    if (!mpu_init()) {
        while (1) { delay(1000); }   // arret : corriger le cablage puis appuyer sur RST
    }

    connectWiFiAtStart();
    client.setServer(MQTT_SERVER, MQTT_PORT);
    client.setBufferSize(512);       // le JSON est plus long que le tampon par defaut (256)

    Serial.printf("[OK] Modele : %d mesures par fenetre (%.0f ms entre deux mesures), %d classes\n",
                  EI_CLASSIFIER_RAW_SAMPLE_COUNT, (float)EI_CLASSIFIER_INTERVAL_MS,
                  EI_CLASSIFIER_LABEL_COUNT);
    Serial.println("Surveillance continue : un resultat toutes les ~4 secondes.");
}

// ---------------------------------------------------------------------------
// LOOP : acquisition d'une fenetre -> inference -> affichage -> MQTT
// ---------------------------------------------------------------------------
void loop() {

    // 0. Reconnexion Wifi / MQTT si necessaire
    ensureConnections();

    // 1. Acquisition d'une fenetre complete a la frequence d'entrainement (62,5 Hz)
    const unsigned long interval_us = (unsigned long)(EI_CLASSIFIER_INTERVAL_MS * 1000.0f);
    unsigned long next_tick = micros();

    for (size_t ix = 0; ix < EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE; ix += 3) {
        next_tick += interval_us;

        float ax, ay, az;
        if (!mpu_read_accel(ax, ay, az)) {
            Serial.println("[ERREUR] Lecture du capteur impossible (fil debranche ?)");
            delay(500);
            return;   // on recommence une fenetre complete
        }
        features_buffer[ix]     = ax;
        features_buffer[ix + 1] = ay;
        features_buffer[ix + 2] = az;

        client.loop();   // garde la connexion MQTT vivante pendant l'acquisition

        while ((long)(micros() - next_tick) < 0) {
            yield();
        }
    }

    // 2. Preparation du signal pour Edge Impulse
    signal_t signal;
    int err = numpy::signal_from_buffer(features_buffer, EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE, &signal);
    if (err != 0) {
        Serial.print("[ERREUR] signal_from_buffer: ");
        Serial.println(err);
        return;
    }

    // 3. Inference
    ei_impulse_result_t result = { 0 };
    EI_IMPULSE_ERROR res = run_classifier(&signal, &result, debug_nn);
    if (res != EI_IMPULSE_OK) {
        Serial.print("[ERREUR] run_classifier: ");
        Serial.println(res);
        return;
    }

    // 4. Classe la plus probable
    const char* best_label = "inconnu";
    float best_score = 0.0f;
    for (size_t ix = 0; ix < EI_CLASSIFIER_LABEL_COUNT; ix++) {
        float val = result.classification[ix].value;
        if (val > best_score) {
            best_score = val;
            best_label = result.classification[ix].label;
        }
    }
    bool fiable = (best_score >= CONF_THRESHOLD);

    // 5. AFFICHAGE dans le Serial Monitor
    Serial.println("--------------------------------------------");
    Serial.printf("Resultat : %s (%.0f %%)%s\n", best_label, best_score * 100.0f,
                  fiable ? "" : "  [confiance faible]");
    for (size_t ix = 0; ix < EI_CLASSIFIER_LABEL_COUNT; ix++) {
        Serial.printf("   %-16s : %.2f\n", result.classification[ix].label,
                      result.classification[ix].value);
    }
    Serial.printf("Temps de calcul : DSP = %d ms, reseau = %d ms\n",
                  result.timing.dsp, result.timing.classification);

    // 6. ENVOI MQTT (JSON)
    if (client.connected()) {
        String json = String("{\"device\":\"") + DEVICE_NAME + "\","
                    + "\"classe\":\"" + String(best_label) + "\","
                    + "\"confidence\":" + String(best_score, 3) + ","
                    + "\"fiable\":" + (fiable ? "true" : "false") + ","
                    + "\"scores\":{";
        for (size_t ix = 0; ix < EI_CLASSIFIER_LABEL_COUNT; ix++) {
            json += String("\"") + result.classification[ix].label + "\":"
                  + String(result.classification[ix].value, 3);
            if (ix < EI_CLASSIFIER_LABEL_COUNT - 1) json += ",";
        }
        json += String("},\"dsp_ms\":") + String(result.timing.dsp)
              + ",\"nn_ms\":" + String(result.timing.classification) + "}";

        bool ok1 = client.publish(TOPIC_JSON, json.c_str());
        bool ok2 = client.publish(TOPIC_CLASSE, best_label);

        Serial.println((ok1 && ok2) ? "MQTT : resultat envoye" : "MQTT : echec de l'envoi");
        Serial.println(json);
    } else {
        Serial.println("MQTT : non connecte, resultat non envoye");
    }
}
