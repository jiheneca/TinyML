# TinyML — Santé et pénibilité au travail

Projet noté du module TinyML (M. DJEMAA), ISIS Castres, FIE4.
Auteure : Jihene.

Deux modèles TinyML tournent sur des ESP32, publient leur résultat en MQTT, et Node-RED déclenche une alarme (dashboard + LED) quand les deux modèles sont critiques en même temps.

**Documentation complète (architecture, câblage, résultats Edge Impulse, démo) : voir le [Wiki](../../wiki/TinyML).**

## Les deux modèles

| Modèle | Capteur | Classes | Données | Résultat (test, int8) |
|---|---|---|---|---|
| Mouvement | MPU6050 (accéléromètre) | Repos, Geste normal, Geste répétitif | collectées avec mon téléphone | 100 % (6 échantillons de test) |
| Cardiaque | MAX30102 (rythme cardiaque) | repos, activité légère, activité soutenue | PMData (Fitbit), personnes p02 à p05 | 86,61 % |

Source des données du modèle cardiaque : Thambawita et al., *PMData: A Sports Logging Dataset*, ACM MMSys 2020, https://datasets.simula.no/pmdata (dépôt OSF : https://osf.io/vx4bk, données de p02 à p05 téléchargées fichier par fichier), licence CC BY 4.0.

## Architecture

- **ESP32 accéléromètre** : modèle mouvement, publie sur `esp32/tinyml/mouvement`
- **ESP32 slave** : MAX30102 + DHT11, modèle cardiaque, publie sur `tinyml/cardiaque`
- **ESP32 Pilotage** : LED (alarme) et bouton (acquittement)
- **ESP32 Master** : lit par I2C le code d'erreur du slave
- **Raspberry Pi** : broker MQTT (port 1883) et Node-RED (port 1880)

## Contenu du dépôt

| Dossier / fichier | Contenu |
|---|---|
| `code/` | un dossier par carte ESP32 (accéléromètre, slave, Pilotage, Master) |
| `flows.json` | export Node-RED (onglet « TinyML ») |
| `edge-impulse/` | les deux bibliothèques Arduino exportées d'Edge Impulse (`.zip`) |
| `dataset/` | script de construction du jeu de données cardiaque et source des données |

## Utilisation

1. Dans l'Arduino IDE : *Croquis > Inclure une bibliothèque > Ajouter la bibliothèque .ZIP*, pour chacun des deux `.zip` de `edge-impulse/`. Installer aussi la bibliothèque `PubSubClient`.
2. Dans chaque sketch, renseigner le mot de passe WiFi (remplacé par `"..."` dans ce dépôt).
3. Téléverser chaque sketch sur sa carte (carte FireBeetle ESP32).
4. Dans Node-RED : *Menu > Importer*, choisir `flows.json`.
5. Ouvrir le dashboard : `http://<IP du Raspberry Pi>:1880/dashboard/sante-tinyml`.

## Messages MQTT

| Topic | Contenu |
|---|---|
| `esp32/tinyml/mouvement` | JSON du modèle mouvement (classe, confiance, scores, temps) |
| `tinyml/cardiaque` | `{"classe":"activite_legere","confiance":0.78}` |
| `tinyml/alarme` | état de l'alarme (calculé par Node-RED) |
| `esp32/output` | `1` ou `0` : allume ou éteint la LED du Pilotage |
| `esp32/button` | état du bouton du Pilotage |
| `esp32/error` | code d'erreur du slave |

## Alarme

Une alarme est déclenchée quand le mouvement est **Geste répétitif** et le cardiaque **activité soutenue**, avec une confiance d'au moins 0,80. La LED du Pilotage s'allume. Un appui sur le bouton du Pilotage acquitte l'alarme, éteint la LED et met l'alarme en silence pendant 30 s.
