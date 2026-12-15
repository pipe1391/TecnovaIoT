// Ejemplo: actualizar el firmware por WiFi (OTA), sin cable USB.
//
// Es el ejemplo CaptivePortal con UNA linea mas: tecnova->enableOTA(). La
// primera vez se carga por USB, como siempre; de ahi en adelante, por la red.
// Ver "Actualizar por WiFi (OTA)" en el README.
//
// ANTES DE LA PRIMERA CARGA: elegi la tabla de memoria con dos zonas de
// programa de 1.9 MB. Con la de fabrica este ejemplo ya ocupa el 97 % con
// el nucleo 4.0.0 que instala hoy el IDE de Arduino (86 % con el 2.0.17), y
// cualquier sensor que le agregues puede no entrar. Despues no se puede
// cambiar por OTA, solo por USB.
//   - PlatformIO: board_build.partitions = min_spiffs.csv
//   - IDE de Arduino: Herramientas > Partition Scheme > Minimal SPIFFS
//
// COMO PROBARLO (PlatformIO):
//   1. Carga este sketch por USB y configura el equipo desde el portal
//      (ver examples/CaptivePortal).
//   2. En el Monitor Serie (921600 baud) aparece algo como:
//        [TecnovaOTA] Listo para recibir firmware por WiFi: tecnova-a1b2c3.local (IP 192.168.1.50)
//   3. Agrega a tu platformio.ini un entorno para subir por WiFi:
//        [env:ota]
//        extends = env:esp32dev
//        upload_protocol = espota
//        upload_port = 192.168.1.50
//        upload_flags =
//            --auth=${sysenv.TECNOVA_OTA_CLAVE}
//            --host_port=3233
//      La clave es el password del dispositivo en Tecnova. Guardala una sola
//      vez en tu computador en vez de escribirla en el proyecto (PowerShell:
//      setx TECNOVA_OTA_CLAVE '...' y reabri VS Code).
//   4. Cambia algo (por ejemplo, la VERSION de abajo), elegi el entorno "ota"
//      y subi. El equipo se reinicia solo con el programa nuevo.
//
// Desde el IDE de Arduino: el equipo aparece en Herramientas > Puerto como
// un puerto de red (tecnova-a1b2c3), y la clave se pide al subir.
//
// Si dice "Authenticating...OK" y despues "No response from device", el
// Firewall de Windows no deja que el equipo se conecte de vuelta a tu
// computador: ver el README.

#include <TecnovaIoT.h>
#include <TecnovaProvisioning.h>

#define VERSION "1"

TecnovaIoT *tecnova = nullptr;

unsigned long lastRead = 0;

void setup()
{
	Serial.begin(921600);
	Serial.println("Firmware version " VERSION);

	String wifiSsid, wifiPassword, deviceId, devicePassword;
	TecnovaProvisioning::begin(wifiSsid, wifiPassword, deviceId, devicePassword);

	tecnova = new TecnovaIoT(deviceId, devicePassword);
	tecnova->begin(wifiSsid.c_str(), wifiPassword.c_str());

	// La linea de la OTA. Sin parametros, la clave es el password del
	// dispositivo: distinta en cada equipo y sin escribirla en el codigo.
	tecnova->enableOTA();

	TecnovaProvisioning::confirmSuccess();
}

void loop()
{
	TecnovaProvisioning::checkReconfigureButton();

	// La OTA se atiende adentro de loop(): si un loop() se traba (delay()
	// largos), la carga por WiFi no arranca.
	tecnova->loop();

	if (millis() - lastRead > 2000)
	{
		lastRead = millis();
		float temperaturaC = 20.0 + random(0, 100) / 10.0;
		tecnova->setValue("temperatura", temperaturaC);
	}

	delay(50);
}
