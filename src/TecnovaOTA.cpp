// Actualización del firmware por WiFi (OTA) -- ver enableOTA() en
// TecnovaIoT.h y "Actualizar por WiFi (OTA)" en el README.
//
// Vive en un archivo aparte a propósito: TecnovaIoT.cpp solo conoce un
// puntero a función (_otaLoop) que enableOTA() completa. Si el proyecto
// nunca llama a enableOTA(), nada usa este archivo y el linker no lo trae,
// ni a ArduinoOTA ni a mDNS: el firmware no crece ni un byte.
//
// Por dentro es ArduinoOTA, la del núcleo de Arduino para ESP32: la misma
// que usan PlatformIO (upload_protocol = espota) y el IDE de Arduino para
// subir por la red. La clave nunca viaja tal cual: el equipo manda un
// desafío y la computadora responde con un hash (MD5) armado con la clave.

#include "TecnovaIoT.h"

#include <WiFi.h>
#include <ArduinoOTA.h>

namespace
{
	String _otaPassword;
	String _otaHostname;  // vacío = "tecnova-" + MAC, que se arma al conectar
	bool _otaStarted = false;
	IPAddress _otaShownIp; // última IP impresa: si el router le da otra, se avisa de nuevo
	int _otaLastPercent = -1;

	const char *_otaErrorText(ota_error_t error)
	{
		switch (error)
		{
		case OTA_AUTH_ERROR:
			return "clave incorrecta";
		case OTA_BEGIN_ERROR:
			return "el firmware no entra en la memoria (revisa la tabla de particiones, ver el README)";
		case OTA_CONNECT_ERROR:
			return "no se pudo conectar con la computadora";
		case OTA_RECEIVE_ERROR:
			return "se corto la recepcion (senal WiFi debil?)";
		case OTA_END_ERROR:
			return "el firmware llego incompleto o danado";
		default:
			return "error desconocido";
		}
	}

	// Se llama en cada vuelta de TecnovaIoT::loop().
	void _otaLoopImpl()
	{
		// ArduinoOTA abre un puerto y se anuncia por mDNS: recién tiene
		// sentido con el WiFi conectado.
		if (WiFi.status() != WL_CONNECTED)
		{
			return;
		}

		if (!_otaStarted)
		{
			if (_otaHostname.length() == 0)
			{
				uint8_t mac[6];
				WiFi.macAddress(mac);
				char name[20];
				snprintf(name, sizeof(name), "tecnova-%02x%02x%02x", mac[3], mac[4], mac[5]);
				_otaHostname = name;
			}
			ArduinoOTA.setHostname(_otaHostname.c_str());
			ArduinoOTA.setPassword(_otaPassword.c_str());

			ArduinoOTA.onStart([]() {
				_otaLastPercent = -1;
				Serial.println("[TecnovaOTA] Llegando un firmware nuevo...");
			});
			ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
				int percent = total ? (int)(done * 100ULL / total) : 0;
				if (percent / 10 != _otaLastPercent / 10) // de a 10 %
				{
					_otaLastPercent = percent;
					Serial.printf("[TecnovaOTA] %d %%\n", percent);
				}
			});
			ArduinoOTA.onEnd([]() {
				Serial.println("[TecnovaOTA] Listo: reiniciando con el firmware nuevo.");
			});
			ArduinoOTA.onError([](ota_error_t error) {
				Serial.printf("[TecnovaOTA] Fallo la carga: %s. Sigue el firmware anterior.\n", _otaErrorText(error));
			});

			ArduinoOTA.begin();
			_otaStarted = true;
		}

		// La dirección para subir: al empezar, y de nuevo si el router le da
		// otra IP después de un corte.
		if (WiFi.localIP() != _otaShownIp)
		{
			_otaShownIp = WiFi.localIP();
			Serial.printf("[TecnovaOTA] Listo para recibir firmware por WiFi: %s.local (IP %s)\n",
						  _otaHostname.c_str(), _otaShownIp.toString().c_str());
		}

		ArduinoOTA.handle();
	}
}

void TecnovaIoT::enableOTA(const char *password, const char *hostname)
{
	_otaPassword = (password && password[0]) ? String(password) : _devicePassword;
	if (_otaPassword.length() == 0)
	{
		Serial.println("[TecnovaOTA] Sin clave no se habilita la OTA: cualquiera en el mismo WiFi podria cargar otro programa.");
		return;
	}
	_otaHostname = (hostname && hostname[0]) ? String(hostname) : String();
	_otaLoop = _otaLoopImpl;
}
