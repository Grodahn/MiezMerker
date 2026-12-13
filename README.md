# MiezMerker

<img src="app/src/assets/branding/logo.png" alt="MiezMerker" width="160">

**Streunerkatzen an Futterstellen wiedererkennen – auch dort, wo es kein Internet gibt.**

[English version](#english-version) · [Entwicklungsstand](#entwicklungsstand) · [Lokal ausprobieren](#lokal-ausprobieren) · [Dokumentation](#dokumentation)

## Worum geht es?

MiezMerker ist ein öffentlich entwickeltes Hardware- und Softwareprojekt für Tierheime,
Tierschutzvereine und Ehrenamtliche, die Streunerkatzen an Futterstellen versorgen.
Es soll vorhandene Tiermikrochips nutzen, um wiederkehrende Katzen zu erkennen und
ihre Besuche nachvollziehbar zu machen – ohne dass jede Futterstelle eine
Internetverbindung benötigt.

Das System ist für den kostengünstigen Eigenbetrieb durch Tierschutzorganisationen
konzipiert. Ein erster praktischer Einsatz in einem Tierheim in Düren ist nach
erfolgreicher Hardware- und Feldvalidierung vorgesehen.

> **Entwicklungsstatus: Feld-Alpha / Prototyp.** Backend, Feld-App und flashbare
> ESP32-Firmware sind vorhanden. Der echte 134,2-kHz-Tierchip-Leser ist noch nicht
> integriert und der vollständige Hardware-zu-Katzenansicht-Durchlauf noch nicht
> abgenommen. MiezMerker ist daher noch kein produktionsreifes Tierbeobachtungssystem.

### Was soll MiezMerker im Tierschutz ermöglichen?

- An mehreren Futterstellen nachvollziehen, welche gechipten Katzen dort
  beobachtet wurden und wann sie zuletzt gesehen wurden.
- Bekannte Katzen mit eigenen Namen, Stammdaten und Fotos verwalten sowie
  Beobachtungen unbekannter Chips erkennen, ohne automatisch deren Besitzer
  zu ermitteln.
- Näpfe registrieren, Futterstellen zuordnen und historische Zuordnungen erhalten,
  auch wenn Hardware später umzieht.
- Beobachtungen mit dem Smartphone vor Ort einsammeln, zwischenspeichern und
  später bei vorhandener Internetverbindung an den Server übertragen.
- Mehrere Organisationen unabhängig voneinander betreiben und ausgewählte
  Informationen zur gemeinsamen Versorgung gezielt freigeben.

Ein Chip-Read weist die Erkennung eines Chips nach, nicht zwingend eine Futteraufnahme.
Ungechipte oder nicht erfasste Katzen bleiben auf diesem Weg unsichtbar.
Das System ist kein GPS-Tracker oder Ersatz für die persönliche Betreuung vor Ort.

## So funktioniert es

```mermaid
flowchart TD
    RFID["134,2 kHz FDX-B Tierchip<br/>Reader-Anbindung noch offen"] --> NODE["ESP32-C3 NapfNode<br/>dauerhaftes Beobachtungslog"]
    NODE -->|"BLE · vor Ort auch offline"| APP["Mobile Feld-PWA<br/>lokale Speicherung / Outbox"]
    APP -->|"ACK erst nach lokalem Speichern"| NODE
    APP -->|"HTTPS · später online"| SERVER["Spring Boot / PostgreSQL<br/>unveränderliche Rohbeobachtungen"]
    SERVER --> VISITS["Zeitrekonstruktion und abgeleitete Besuche"]
    VISITS --> WEB["Feld-App und Admin-Weboberfläche"]
```

1. **NapfNode:** Ein registrierter ESP32-C3 erfasst Beobachtungen und speichert
   sie dauerhaft mit stabilen Ereignisidentitäten. Die Zielhardware nutzt einen
   134,2-kHz-FDX-B-Reader; momentan sind Entwicklungs-Testeingaben vorgesehen.
   Ein unregistrierter Node zeichnet keine Katzenbesuche auf.
2. **Feld-App:** Helferinnen und Helfer synchronisieren Näpfe über Bluetooth Low
   Energy (BLE). Die installierbare PWA speichert Daten zunächst in IndexedDB
   und bestätigt dem Node erst danach die Übernahme. Ein BLE-ACK ist noch kein
   Nachweis, dass der Server die Daten erhalten hat.
3. **Backend:** Sobald Internet verfügbar ist, lädt die App die Daten aus ihrer
   lokalen Outbox hoch. Wiederholungen werden idempotent verarbeitet; unveränderliche
   Rohbeobachtungen bleiben die Grundlage für serverseitig abgeleitete Besuche.
4. **Auswertung:** Die Feld-App zeigt Futterstellen, Katzen und deren Aktivität.
   Das Admin-Webinterface verwaltet zusätzlich Mitglieder, Napfzuordnungen,
   Rohbeobachtungen und Besuchshistorien.

Die mobile Feld-PWA zielt auf Android Chrome mit Web Bluetooth. Online stehen
Home, Sync, Futterstellen und Katzen zur Verfügung; offline ist der berechtigte
Sync möglich, nicht die gesamte Verwaltung. Eine native Android-App mit nativen
BLE-APIs als Ersatz der PWA ist geplant ([#177](https://github.com/Grodahn/MiezMerker/issues/177)), aber noch nicht umgesetzt.

### Daten, Zeit und Sicherheit

- **Mandantentrennung:** Jede Organisation besitzt ihre eigenen Katzenprofile,
  Futterstellen und Beobachtungen. Mehrere Mitgliedschaften sind möglich. Ein
  globaler SYSADMIN kann Organisationen verwalten, ohne automatisch Einblick in
  deren Fachdaten zu erhalten.
- **Gezielte Freigaben:** Organisationsübergreifende Pflegehinweise und freigegebene
  Besuchszusammenfassungen sind als serverseitige, lesende Online-Projektionen
  umgesetzt. Eine gleiche Chipnummer oder sichtbare Organisation gewährt keinen
  automatischen Zugriff auf fremde Daten.
- **Offline-Autorisierung:** Gerätegebundene signierte Berechtigungen und
  kryptografische Geräteidentitäten trennen BLE-Autorisierung von der HTTP-Sitzung.
  Es wird kein gemeinsames Organisationsgeheimnis an Näpfe verteilt.
- **Zeitrekonstruktion:** Interne monotone ESP32-Zeit und persistente Boot-Epochen
  bilden die Basis für die spätere Zeitrekonstruktion ohne verpflichtende externe
  RTC. Zeitunsicherheit wird ausdrücklich dargestellt; weder Uploadzeit noch
  aktuelle Napfzuordnung dienen als Ersatz für unbekannte Beobachtungszeiten.

Die lokale Entwicklung läuft standardmäßig mit `FIELD_ALPHA_PHONE_CLOCK`.
Dabei ist die Smartphone-Zeit für die Offline-Autorisierung **nicht
kryptografisch vertrauenswürdig**; insbesondere lässt sich der Ablauf einer
Berechtigung durch Rückdatieren umgehen, wenn Credential und passender privater
AppDevice-Schlüssel vorliegen. Das ist eine bewusst akzeptierte Alpha-Grenze,
keine Produktionssicherheit. Für gehärtete Releases ist
`SIGNED_BACKEND_TIME` mit unabhängig hinterlegtem Issuer-Schlüssel und
attestierter Server-Uhr vorgesehen. Widerruf auf einem vollständig offline
betriebenen Gerät kann nicht unmittelbar erzwungen werden.

Details: [Zeit- und Sicherheitsarchitektur](docs/adr/0017-boot-epoch-time-reconstruction.md),
[Alpha-Standard und Signed-Release-Pfad](docs/issue195-default-clock-policy.md),
[Freigaben](docs/api/shared-care.md).

## Entwicklungsstand

| Bereich | Aktueller Stand |
| --- | --- |
| Backend / Verwaltung | Java 21, Spring Boot, PostgreSQL, Flyway; Mandanten, Mitglieder, Futterstellen, Katzen/Fotos, Napfregistrierung und Besuchsverarbeitung implementiert |
| Mobile Feld-App | Installierbare React/TypeScript-PWA, Web Bluetooth, geführte Napfregistrierung, lokaler Sync und separater Backend-Upload implementiert |
| Firmware | Portabler C++20-Core, flashbarer ESP-IDF-6.1-Port für ESP32-C3 SuperMini, NVS-Persistenz und NimBLE/GATT; Board- und BLE-Teile praktisch erprobt, Dev-Testeingaben vorhanden |
| Zeit / Sicherheit | Boot-Epochen, Zeitbelege, rekonstruierte Zeitintervalle, Claiming und Offline-Sicherheitsmodelle implementiert; abschließende Abnahme offen |
| Reale RFID-Hardware | UART-Diagnose und Reader-Integration für 134,2-kHz-FDX-B noch offen ([#202](https://github.com/Grodahn/MiezMerker/issues/202), [#203](https://github.com/Grodahn/MiezMerker/issues/203)); Antennengeometrie und Leserate zu validieren |
| Feldabnahme | Vollständiger echter RFID-Read → BLE → Upload → Besuch sowie angestrebte 48-h-Powerbank-Laufzeit noch nicht abgenommen |
| Bereitstellung | CI-geprüfte Feld-Alpha-Artefakte und abgesicherter Linux-Pull-Client vorhanden; Hosting-/Produktionsfreigabe separat |

Die automatisierten Host-, Browser- und Buildtests ersetzen keine physische
Abnahme. Vor Produktivbetrieb sind außerdem die Release-Gates für Demo-Daten und
Testeingaben ([#113](https://github.com/Grodahn/MiezMerker/issues/113)), lokale Dev-CA
([#151](https://github.com/Grodahn/MiezMerker/issues/151)) sowie die sichere
Zeit-/Issuer-Konfiguration zu erfüllen.

Als nächste praktische Schritte stehen insbesondere an:

- Reader-Protokoll anhand echter UART-Daten ermitteln und Reader anbinden
  ([#202](https://github.com/Grodahn/MiezMerker/issues/202), [#203](https://github.com/Grodahn/MiezMerker/issues/203)); Antenne und Leserate prüfen
  ([#3](https://github.com/Grodahn/MiezMerker/issues/3)).
- Durchgängige physische Abnahme inklusive Neustart, offline Sync, Upload,
  Zeitrekonstruktion und Katzenansicht ([#13](https://github.com/Grodahn/MiezMerker/issues/13), [#134](https://github.com/Grodahn/MiezMerker/issues/134)),
  einschließlich 48-h-Laufzeittest ([#12](https://github.com/Grodahn/MiezMerker/issues/12)).
- Sichere Bereitstellung und getrennte Freigabe von Test- und Produktivbetrieb
  ([#152](https://github.com/Grodahn/MiezMerker/issues/152)); geplante Android-Migration ([#177](https://github.com/Grodahn/MiezMerker/issues/177)).

Weitere offene Arbeiten und Erweiterungen stehen in den [GitHub Issues](https://github.com/Grodahn/MiezMerker/issues),
unter anderem Einladungen per E-Mail und die noch explorative Anbindung von
Vermisstenregistern.

## Lokal ausprobieren

Für die Webanwendungen reichen Git, JDK 21 (Maven Wrapper enthalten), Node.js
24 LTS (mindestens 24.15.0), npm, Python 3.10+ (`python` im PATH für die
Icon-Generierung) und Docker Compose oder ein lokaler PostgreSQL-18.6-Server.
CMake ≥ 3.22 und ein C++20-Compiler werden für die Host-Firmware/Simulator-Tests
benötigt; ESP-IDF 6.1 erst für den echten Board-Build.

Aus dem Repository-Root:

```sh
docker compose up -d --wait postgres
```

Terminal 1 (einmaliger Bootstrap einer leeren lokalen Datenbank; Beispielwerte
nur für ein isoliertes lokales Setup, nicht für Produktivbetrieb):

```sh
cd backend
BOOTSTRAP_ADMIN_EMAIL=admin@example.org \
BOOTSTRAP_ADMIN_PASSWORD=local-example-password-1 \
COOKIE_SECURE=false ./mvnw spring-boot:run
```

Terminal 2:

```sh
cd app
npm ci
npm run dev
```

- Feld-PWA: [http://127.0.0.1:5173/](http://127.0.0.1:5173/)
- Verwaltung: [http://127.0.0.1:5173/admin/](http://127.0.0.1:5173/admin/)
- Backend: Port 8080, Health `/api/v1/health`, Version `/api/v1/version`,
  HTTP-Vertrag `/api/v1/openapi`

Vite leitet API und Admin-URLs an das Backend weiter; beide Oberflächen nutzen
dieselbe Origin. Der Bootstrap erzeugt einen Organisationsadmin, keinen
globalen SYSADMIN. Datenbankzugriff und Port lassen sich über
`DB_URL`, `DB_USER`, `DB_PASSWORD` und `PORT` konfigurieren; bei geänderten
Ports auch den Vite-Proxy anpassen. `docker compose down` behält das Datenvolume.
Unter PowerShell benutzt man `.\mvnw.cmd` und setzt Variablen mit `$env:`.

**Drei weiterführende Einstiege:**

- [Bootstrap](docs/bootstrap.md) und [DEMO ONLY](docs/dev-demo.md):
  lokales Setup ohne Napf bzw. explizite Demo mit fünf Katzen und einer
  Futterstelle. Demo-Daten nur in isolierten Entwicklungsdatenbanken verwenden.
- [Field-Alpha-Onboarding](docs/issue195-default-clock-policy.md) und
  [ESP32-Board-Anleitung](firmware-esp32/README.md): issuerbasierte
  Registrierung, Firmware-Build/Flash und Android-HTTPS/Web Bluetooth. Für
  dauerhaftes Gerätevertrauen den Issuer-Schlüssel persistent außerhalb von
  Git verwahren und den öffentlichen Schlüssel unabhängig in der Firmware pinnen.
- [Collector-Feldvalidierung](docs/collector-validation.md): lokalen und
  backendseitigen Sync getrennt testen. Der Vite-Devserver registriert keinen
  Service Worker. Für Offline-Tests ein gebautes Bundle via `npm run build`
  und `npm run preview` verwenden; einmal online laden und die
  Worker-Aktivierung abwarten.

Die lokalen Default-Builds sind **Feld-Alpha**, keine Produktionsartefakte.
[Signed UTC / Release-Onboarding](docs/local-onboarding.md) beschreibt den
bewusst separat konfigurierten gehärteten Pfad.

## Repository-Struktur

| Pfad | Inhalt |
| --- | --- |
| [app/](app/) | Mobile React/TypeScript/Vite-PWA; Dexie, Web Bluetooth und Web Crypto |
| [backend/](backend/) | Java/Spring Boot, REST-API, Spring Security, JPA, Flyway und Thymeleaf-Admin |
| [firmware-core/](firmware-core/) | Portabler C++20-Core für Beobachtung, Persistenz und Hardware-Ports |
| [firmware-esp32/](firmware-esp32/) | ESP-IDF-Anwendung, NVS-/NimBLE-Adapter, Board-Werkzeuge und Hardware-Nachweise |
| [simulator/](simulator/) | Deterministischer Simulator, der den echten Firmware-Core nutzt |
| [protocol/](protocol/) | Versionierter BLE-Vertrag, Nachrichtenformate und Interoperabilitäts-Fixtures |
| [hardware/](hardware/) | Hardware-Dokumentationsbereich; Schaltplan/BOM noch im Aufbau |
| [diagnostics/](diagnostics/) | Gemeinsamer stabiler Fehlercode-Katalog |
| [scripts/](scripts/) | Entwicklungs-, Test-, Provisionierungs- und Deployment-Werkzeuge |
| [docs/](docs/) | Architektur, Entscheidungen (ADRs), Bedienung und Abnahmen |

## Entwickeln und testen

Gezielte Tests und die verbindliche Reihenfolge von Vertrags-/Risikoprüfung,
Implementierung, Review, Regression und CI: [Teststrategie](docs/testing.md)
und [AGENTS.md](AGENTS.md).

Beispiel für einen lokalen Host-Build (kein ESP32 erforderlich):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Backend und HTTP-Vertrag (aus dem Repository-Root):

```sh
cd backend
./mvnw verify
cd ../app
npm ci
npm run api:check
npm test
npm run build
```

Backend-DTOs sind die einzige HTTP-Schemaquelle. Nach einer beabsichtigten
API-Änderung und Backend-Export per `npm run api:generate` in `app/`
`backend/openapi/v1.json` und `app/src/api/generated.ts` aktualisieren und
einchecken. Der BLE-Vertrag bleibt davon unabhängig. Die CI prüft die
generierten Dateien auf Drift, testet mit PostgreSQL, Playwright und den
verschiedenen ESP32-/Sicherheitsprofilen; lokal sind H2-Tests ohne PostgreSQL möglich.
Für Browser-Tests: `npx playwright install chromium` und
`npm run test:e2e` nach Maßgabe der [Testdokumentation](docs/testing.md).

## Bereitstellung und Betrieb

MiezMerker ist auf Self-Hosting ausgelegt. Die CI erstellt für die interne
Feld-Alpha ein gemeinsam geprüftes Backend-JAR und PWA-Bundle. Erst wenn die
vorgeschriebenen Workflows für denselben Commit erfolgreich sind, werden diese
Artefakte zur Übernahme durch den nativen Linux-Pull-Client freigegeben.
Dieser aktualisiert Java und statische Dateien gemeinsam, prüft Checksummen und
Health und hält bei Änderungen der Flyway-Migrationen zur lokalen Freigabe an.

HTTPS (gleiche Origin für PWA, API und Admin), dauerhaftes PostgreSQL, persistente
Katzenfotos, Issuer-Schlüssel und gemeinsame, konsistente Backups gehören zur
Betreiberkonfiguration. Ein Anwendungsrollback setzt keine Datenbankmigration
zurück. Die Entwicklungs-Compose-Datei ist keine Produktionskonfiguration.
Die Pipeline ist keine öffentliche Produktivfreigabe; die tatsächliche
Host-/Recovery-Abnahme bleibt separat.

Details: [Deployment-Artefakte und Pull-Client](docs/deployment-artifacts.md),
[SYSADMIN-Betrieb](docs/sysadmin.md), [Katzenfotos und Backups](docs/cat-photos.md).
Für [eigene Installationen](docs/deployment-artifacts.md#independent-installation)
genügt die öffentliche Dokumentation. Nur berechtigte Betreiber haben Zugriff
auf die interne Betriebsdokumentation unserer Feld-Alpha-Testinstanz auf der
[DevTerm-Dienstseite für MiezMerker](https://github.com/Grodahn/DevTerm/blob/main/docs/services/miezmerker.md).

## Dokumentation

| Thema | Einstieg |
| --- | --- |
| Architektur und Entscheidungen | [Architektur (Fundament)](docs/architecture.md), [ADRs](docs/adr/) – neuere ADRs und Issue-Verträge ergänzen den historischen Stand |
| BLE, Zeit und Persistenz | [BLE-Protokoll](protocol/ble/README.md), [Zeit-ADR](docs/adr/0017-boot-epoch-time-reconstruction.md), [Zeitprojektionen](docs/node-temporal-projections.md), [Intervallbesuche](docs/issue133-temporal-visits.md) |
| Sicherheit und Freigaben | [Sharing-ADR](docs/adr/0016-cross-organization-sharing.md), [Shared-care-API](docs/api/shared-care.md), [Sicherheits-Abnahmeprotokoll](docs/issue99-security-acceptance.md) |
| Hardware und Firmware | [ESP32-C3](firmware-esp32/README.md), [Core](firmware-core/README.md), [Board-Messungen](firmware-esp32/hardware/issue108.md), [Windows-Firmware-Entwicklung](docs/windows-firmware-development.md) |
| Fehlersuche | [Fehlercodes](docs/error-codes.md), [Claim-Diagnose](docs/claim-diagnostics.md), [Alpha-/Zeit-Policy](docs/issue195-default-clock-policy.md) |
| UX / Bedienung | [Feld-App-Shell](docs/ui-ux/app-shell.md), [freigegebene Designrichtung](docs/ui-ux/approved-round-2.md) (Mockup, kein aktueller Screenshot) |
| Tests / Simulation | [Teststrategie](docs/testing.md), [Simulator](simulator/README.md), [Collector-Validierung](docs/collector-validation.md) |

## Mitmachen

Feedback und Beiträge sind besonders bei RFID-/Antennentechnik, Energiemessung,
Embedded-Entwicklung, mobiler Bedienbarkeit, Sicherheit und Erprobung durch
Tierschutzorganisationen willkommen. Bitte vorhandene [Issues](https://github.com/Grodahn/MiezMerker/issues)
und [Entwicklungsregeln](AGENTS.md) beachten. Das Projekt nutzt auch KI-gestützte
Entwicklung, wobei Tests, Review und nachvollziehbare Abnahmekriterien maßgeblich sind.

Ziel ist eine frei nutzbare, nachvollziehbare Plattform. Im Repository ist
derzeit noch keine ausdrückliche Projektlizenz hinterlegt; die öffentliche
Sichtbarkeit des Quellcodes allein ist keine Nutzungslizenz.

---

## English version

**Recognizing stray cats at feeding stations – even where there is no Internet.**

MiezMerker is a publicly developed hardware and software project for animal
shelters, rescue groups and volunteers caring for stray cats. Its goal is to
identify cats using their existing animal microchips, without requiring an
Internet connection at every feeding station. Organizations are intended to
operate the system themselves; the first intended field deployment is at an
animal shelter in Düren, Germany, after hardware and field validation.

> **Status: field alpha / prototype.** Backend, field PWA and flashable ESP32
> firmware exist. The real 134.2 kHz FDX-B RFID reader is not yet integrated,
> and the complete physical path from chip read to displayed visit remains
> unaccepted. This is not a production-ready monitoring product.

### What the system is intended to do

- Recognize observed microchipped cats, track their last sightings at feeding
  stations and manage local cat profiles and photos.
- Register feeding-station nodes and preserve historical assignments when
  equipment is moved.
- Collect observations offline via a smartphone and upload them when
  connectivity becomes available.
- Support independent organizations and explicit, limited data sharing for
  cooperative animal care.

A chip reading is evidence of detection, not necessarily feeding. Cats without
a readable chip cannot be identified this way. This is not a GPS tracker, owner
lookup service or substitute for in-person animal care.

### How it works

The [system diagram above](#so-funktioniert-es) illustrates the path:
FDX-B reader (pending) → ESP32-C3 node → BLE → durable PWA storage and
outbox → HTTPS → immutable PostgreSQL observations → server-side derived
visits → field and admin interfaces.

- The portable C++20 firmware core is used by both the ESP-IDF 6.1 board port
  and a deterministic simulator. Only claimed nodes record observations.
- Android Chrome and Web Bluetooth are the current mobile target. Local
  durable storage precedes BLE acknowledgements; server upload is a separate
  retryable process. Authorized offline sync does not grant offline access
  to all management functions.
- The backend stores immutable observations, deduplicates retries, and derives
  visits centrally. Historical node assignments and boot-epoch time evidence
  are used instead of guessing unknown observation times.
- Organizations retain their own profiles and observations. Global system
  administration is separate from tenant membership. Cross-organization care
  hints and visit summaries require explicit scoped grants; identical chip IDs
  alone never grant access to data.

The current default local clock policy is `FIELD_ALPHA_PHONE_CLOCK`.
Smartphone time is **not cryptographically trusted** for offline authorization
under this policy. A party with a matching private AppDevice key and credential
can bypass expiration by backdating phone time. Hardened releases instead require
`SIGNED_BACKEND_TIME`, an independently pinned issuer and attested server UTC;
offline revocation cannot be immediate on disconnected nodes.
See [the policy and release contract](docs/issue195-default-clock-policy.md).

A future [native Android app with native BLE access (#177)](https://github.com/Grodahn/MiezMerker/issues/177)
is planned to replace the PWA, not to become a permanently separate collector.
It is not implemented yet.

### Current implementation and next steps

| Area | State |
| --- | --- |
| Backend and administration | Spring Boot, Java 21, PostgreSQL, Flyway; organizations, members, feeding sites, cat profiles/photos, node claims, observations and visits implemented |
| Field application | Installable React/TypeScript PWA, guided node registration, offline BLE collection and separate backend upload implemented |
| ESP32-C3 | Flashable ESP-IDF board port, persistent NVS and NimBLE/GATT; selected physical board/BLE checks recorded; development test inputs available |
| Time and security | Boot epochs, time evidence, interval visit projections, ownership and offline authorization implemented; final acceptance pending |
| Physical RFID | UART diagnosis and actual 134.2 kHz reader adapter pending ([#202](https://github.com/Grodahn/MiezMerker/issues/202), [#203](https://github.com/Grodahn/MiezMerker/issues/203)) |
| Field readiness | Real-reader-to-visit acceptance and target 48-hour power-bank runtime not yet established |
| Deployment | CI-approved internal field-alpha artifacts and guarded Linux pull client implemented; production/host acceptance separate |

Next: validate UART frames, reader and antenna; complete real hardware
end-to-end and time tests ([#13](https://github.com/Grodahn/MiezMerker/issues/13), [#134](https://github.com/Grodahn/MiezMerker/issues/134));
measure runtime ([#12](https://github.com/Grodahn/MiezMerker/issues/12)); advance secure staging/release
([#152](https://github.com/Grodahn/MiezMerker/issues/152)) and the planned Android migration.
Automated tests do not establish physical acceptance, and the demo/mock/dev-CA
release gates must be satisfied before production use.

### Running locally

Prerequisites: Git, JDK 21, Node.js 24 LTS (at least 24.15.0), npm,
Python 3.10+ (the icon generator invokes `python`), and Docker Compose or a
local PostgreSQL 18.6 instance. The checked-in Maven Wrapper downloads Maven.
CMake ≥ 3.22 and a C++20 compiler are required for host firmware builds;
ESP-IDF 6.1 is needed only for board firmware.

From the repository root:

```sh
docker compose up -d --wait postgres
```

Terminal 1 (first local admin on an empty database; local example credentials
only):

```sh
cd backend
BOOTSTRAP_ADMIN_EMAIL=admin@example.org \
BOOTSTRAP_ADMIN_PASSWORD=local-example-password-1 \
COOKIE_SECURE=false ./mvnw spring-boot:run
```

Terminal 2:

```sh
cd app
npm ci
npm run dev
```

Open [the field PWA](http://127.0.0.1:5173/) or
[the admin interface](http://127.0.0.1:5173/admin/).
Vite proxies API and admin requests to the backend on port 8080.
Health/version/OpenAPI: `/api/v1/health`, `/api/v1/version`,
`/api/v1/openapi`. Bootstrap creates an organization admin, not a SYSADMIN.
Database settings: `DB_URL`, `DB_USER`, `DB_PASSWORD`, backend port `PORT`
(adjust the Vite proxy if changed). Compose down preserves its data volume.
In PowerShell use `.\mvnw.cmd` and `$env:` assignments.

For a demo with five cats and a feeding site, follow [DEMO ONLY](docs/dev-demo.md).
For real Android/ESP32 testing follow [field-alpha onboarding](docs/issue195-default-clock-policy.md)
and [board setup](firmware-esp32/README.md). Keep issuer keys persistent
outside Git, pin the public key independently on the board, and use HTTPS.
The Vite dev server does not register a service worker: use a built bundle
(`npm run build`, `npm run preview`), load online and wait for activation before
testing offline reload. Default local builds are field-alpha, not hardened releases.

### Code, tests and self-hosting

See the [repository structure](#repository-struktur) for the components.
For host builds (no ESP32 required):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

From the repository root:

```sh
cd backend
./mvnw verify
cd ../app
npm ci
npm run api:check
npm test
npm run build
```

Backend DTOs own the HTTP OpenAPI contract. After deliberate changes, regenerate
the checked-in schema and types using `npm run api:generate` in `app/` with
a fresh backend export. The BLE contract is separate. CI includes PostgreSQL,
browser tests, generated API drift checks, and ESP32 profile/security builds.
See [testing](docs/testing.md) for targeted tests, browser setup and review gates.

Internal field-alpha deployment uses the tested JAR and PWA artifacts, gated
on mandatory successful CI for the exact commit. The Linux pull client verifies
both artifacts and performs guarded activation and recovery; changed Flyway
migrations require explicit local approval and backup. Host configuration,
HTTPS, persistent PostgreSQL, photos and issuer keys are operator-managed.
Application rollback does not revert database migrations. Production deployment
requires a separately approved release and signed-time configuration.
Follow the public [independent installation guide](docs/deployment-artifacts.md#independent-installation).
Only authorized operators can access [MiezMerker on DevTerm](https://github.com/Grodahn/DevTerm/blob/main/docs/services/miezmerker.md),
the internal operations guide for our field-alpha test instance.

### Documentation

- [Architecture foundation](docs/architecture.md) and [ADRs](docs/adr/) – later
  decisions and issue documents supersede older implementation snapshots.
- [Local bootstrap](docs/bootstrap.md), [demo setup](docs/dev-demo.md),
  [field-alpha default](docs/issue195-default-clock-policy.md), and
  [signed UTC onboarding](docs/local-onboarding.md).
- [ESP32 firmware](firmware-esp32/README.md), [board evidence](firmware-esp32/hardware/issue108.md),
  [firmware core](firmware-core/README.md), [simulator](simulator/README.md),
  [BLE protocol](protocol/ble/README.md).
- [Time reconstruction](docs/adr/0017-boot-epoch-time-reconstruction.md),
  [interval visits](docs/issue133-temporal-visits.md),
  [shared-care API](docs/api/shared-care.md) and [security acceptance record](docs/issue99-security-acceptance.md).
- [Testing](docs/testing.md), [collector validation](docs/collector-validation.md),
  [error codes](docs/error-codes.md), [claim diagnostics](docs/claim-diagnostics.md).
- [Deployment artifacts](docs/deployment-artifacts.md), [SYSADMIN operations](docs/sysadmin.md),
  [cat photos and backup](docs/cat-photos.md).

Contributions and feedback from animal-welfare groups, embedded/RFID developers,
security reviewers and mobile/backend developers are welcome via [GitHub Issues](https://github.com/Grodahn/MiezMerker/issues).
The project uses agent-assisted development with explicit contracts, review and
test evidence; see [AGENTS.md](AGENTS.md).

The goal is a freely reusable and self-hostable platform. No explicit project
license is currently committed; public source visibility alone is not a license
to reuse it.
