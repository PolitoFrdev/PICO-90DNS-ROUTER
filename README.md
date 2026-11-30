# PICO-90DNS-ROUTER

![Board](https://img.shields.io/badge/board-Raspberry%20Pi%20Pico%202%20W-4b8bbe)
![Language](https://img.shields.io/badge/language-C-00599C)
![Status](https://img.shields.io/badge/status-experimental-orange)

## English

### Overview

PICO-90DNS-ROUTER is an experimental IPv4 Wi-Fi router for the Raspberry Pi Pico 2 W. It:

- creates a local Wi-Fi access point;
- connects to an upstream Wi-Fi network;
- provides DHCP to clients on `192.168.4.0/24`;
- performs lightweight TCP/UDP NAT;
- relays DNS requests to the configured 90DNS servers.

The firmware is intended for testing and learning. It is not a replacement for a production router.

### Hardware

- Raspberry Pi Pico 2 W;
- USB connection for flashing and serial logs;
- an upstream 2.4 GHz Wi-Fi network.

### Dependencies

- Raspberry Pi Pico SDK;
- CMake 3.13 or newer;
- Ninja or another CMake-supported build tool;
- a C compiler supported by the Pico SDK.

Set `PICO_SDK_PATH` to your local Pico SDK directory before configuring the build.

### Configure without publishing credentials

`config.h` is intentionally ignored by Git. Create it from the public template and edit it locally:

```powershell
Copy-Item config.h.example config.h
notepad config.h
```

Set these values in `config.h`:

```c
#define WIFI_SSID       "YOUR_UPSTREAM_WIFI_SSID"
#define WIFI_PASSWORD   "YOUR_UPSTREAM_WIFI_PASSWORD"
#define AP_SSID         "PICO-90DNS"
```

The access point is currently open, matching the firmware call to `CYW43_AUTH_OPEN`. Do not use this configuration on an untrusted or public site without adding access-point authentication.

### Build

PowerShell example:

```powershell
$env:PICO_SDK_PATH = "C:\path\to\pico-sdk"
cmake -S . -B build -G Ninja
cmake --build build
```

The generated UF2 file is `build/PICO-90DNS-ROUTER.uf2`. Hold the BOOTSEL button while connecting the Pico, then copy the UF2 file to the mounted Pico drive.

### Network defaults

| Function | Default |
| --- | --- |
| Access-point address | `192.168.4.1` |
| Access-point netmask | `255.255.255.0` |
| DHCP range | `192.168.4.16` – `192.168.4.23` |
| Local DNS listener | UDP `192.168.4.1:53` |
| Primary upstream DNS | `163.172.141.219` |
| Secondary upstream DNS | `207.246.121.77` |

### Current limitations

- IPv4 TCP and UDP traffic only;
- IP fragments are dropped;
- no IPv6 routing;
- finite NAT and DNS request tables;
- the access point is open by default;
- error handling and recovery are still experimental.

### Repository hygiene

Do not commit `config.h`, build output, firmware binaries, or local backup files. If a real password was ever committed to a remote repository, rotate it even after deleting the file: Git history may still contain it.

## Français

### Présentation

PICO-90DNS-ROUTER est un routeur Wi-Fi IPv4 expérimental pour Raspberry Pi Pico 2 W. Le firmware :

- crée un point d’accès Wi-Fi local ;
- se connecte à un réseau Wi-Fi amont ;
- fournit le DHCP sur `192.168.4.0/24` ;
- réalise un NAT TCP/UDP léger ;
- relaie les requêtes DNS vers les serveurs 90DNS configurés.

Le projet sert aux tests et à l’apprentissage. Il ne remplace pas un routeur de production.

### Matériel et dépendances

Il faut un Raspberry Pi Pico 2 W, une connexion USB, un réseau Wi-Fi amont en 2,4 GHz, le Pico SDK, CMake 3.13 ou plus récent, ainsi qu’un outil de compilation comme Ninja. Définissez `PICO_SDK_PATH` vers le dossier local du Pico SDK.

### Configuration locale

Le fichier `config.h` est ignoré par Git pour éviter de publier des identifiants. Créez-le depuis le modèle public :

```powershell
Copy-Item config.h.example config.h
notepad config.h
```

Renseignez uniquement votre SSID et votre mot de passe Wi-Fi amont dans ce fichier local. Le point d’accès Pico est actuellement ouvert, comme l’indique `CYW43_AUTH_OPEN` dans le firmware.

### Compilation et flash

```powershell
$env:PICO_SDK_PATH = "C:\chemin\vers\pico-sdk"
cmake -S . -B build -G Ninja
cmake --build build
```

Le fichier `build/PICO-90DNS-ROUTER.uf2` peut ensuite être copié sur le lecteur du Pico en mode BOOTSEL.

### Réseau par défaut

Le point d’accès utilise `192.168.4.1/24`, distribue des adresses DHCP de `192.168.4.16` à `192.168.4.23` et écoute les requêtes DNS sur UDP 53. Les serveurs DNS amont sont `163.172.141.219` et `207.246.121.77`.

### Limites

Le firmware ne gère actuellement que l’IPv4 TCP/UDP, abandonne les fragments IP, ne route pas l’IPv6 et utilise des tables NAT/DNS de taille limitée. Le point d’accès est ouvert par défaut et le comportement reste expérimental.

### Sécurité

Ne publiez jamais `config.h`, les binaires compilés ou des sauvegardes locales. Si un vrai mot de passe a déjà été envoyé sur GitHub, changez-le même après suppression du fichier, car l’historique Git peut le conserver.
