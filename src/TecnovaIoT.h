// TecnovaIoT -- cliente para conectar un ESP32 a la plataforma IoT Tecnova.
//
// Se encarga de todo lo necesario para que un dispositivo hable con el
// panel: conectar WiFi, autenticarse por HTTPS contra el webhook del
// dispositivo, validar el certificado TLS del broker y del webhook,
// conectar y mantener la sesión MQTT sobre WebSocket seguro (WSS), que se
// reconecta sola (ante un corte de WiFi la librería reinicia el ESP32,
// salvo con setAutoRestart(false)), y mapear los topics del protocolo de
// Tecnova a nombres de variable legibles -- para que el código del
// proyecto solo tenga que preocuparse por leer sus sensores y reaccionar a
// comandos, no por MQTT ni TLS.
//
// Uso típico:
//
//   #include <TecnovaIoT.h>
//
//   TecnovaIoT tecnova("<dId>", "<password>");
//
//   void setup() {
//     Serial.begin(921600);
//     tecnova.onCommand("estado_led", [](JsonVariant valor) {
//       // El panel manda el valor ya tipado: el interruptor y el botón,
//       // un booleano JSON; el deslizador, un número. Se lee con
//       // .as<bool>() / .as<int>(), NUNCA comparando contra el texto
//       // "true" -- eso da false ante un booleano y el LED nunca prende.
//       digitalWrite(LED_BUILTIN, valor["value"].as<bool>() ? HIGH : LOW);
//     });
//     tecnova.begin("<ssid_wifi>", "<password_wifi>");
//   }
//
//   void loop() {
//     tecnova.loop();
//     tecnova.setValue("temperatura", leerTemperatura());
//   }
//
// Ver examples/BasicSensor para un ejemplo completo, y
// examples/CaptivePortal si preferís cargar las credenciales desde un
// portal cautivo en vez de escribirlas en el código (ver
// TecnovaProvisioning.h y el README).
// Ver examples/NetworkTask para usarla en una tarea propia, sin reinicios
// (equipos con pantalla), y examples/OTAUpdate para actualizar el firmware
// por WiFi (enableOTA()).
//
// NOTA PARA QUIEN LEA/MODIFIQUE ESTE CÓDIGO: adentro (ver la sección
// "private" más abajo) hay dos detalles de implementación que vale la
// pena entender, no solo copiar:
//   - _mutex: `mqtt_event_handler` (los callbacks de MQTT_EVENT_DATA,
//     MQTT_EVENT_CONNECTED, etc.) corren en una tarea de FreeRTOS
//     DISTINTA a la que ejecuta tu setup()/loop() -- el propio driver
//     esp_mqtt_client se maneja así internamente. Eso significa que dos
//     "hilos" distintos pueden intentar leer/escribir _variables al mismo
//     tiempo (uno cuando llega un mensaje, otro cuando loop() llama a
//     setValue() o al publicador automático). Sin protegerlo con un mutex,
//     eso puede corromper la memoria de forma intermitente y muy difícil
//     de reproducir. Por eso CUALQUIER acceso a _variables está envuelto
//     en xSemaphoreTake/xSemaphoreGive. Y al revés: nunca se llama a
//     esp-mqtt con _mutex tomado (ver _publishDueVariables(), en el .cpp,
//     que explica el deadlock que eso provocaba).
//   - _pendingCallbacks: cuando llamás a onCommand(), todavía no sabemos
//     qué variables tiene el dispositivo (eso se entera recién adentro de
//     begin(), al consultar el panel) -- por eso los callbacks se guardan
//     "pendientes" y se conectan con la Variable real más adelante.
//
// Repositorio: https://github.com/pipe1391/TecnovaIoT

#ifndef TecnovaIoT_h
#define TecnovaIoT_h

#include <Arduino.h>
#include <ArduinoJson.h>
#include <functional>
#include <vector>
#include "mqtt_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// Se invoca cuando llega desde el panel/app un comando dirigido a una
// variable con onCommand() registrado. El parámetro es el JSON completo
// recibido en "<userId>/<dId>/<variable>/acdata", siempre con la forma
// {"value": ...} -- el dato en sí se saca con value["value"].
//
// QUÉ TIPO LLEGA: lo decide el control que se haya puesto en el panel, y
// siempre viaja tipado, nunca como texto:
//   - Interruptor    -> booleano: {"value": true} / {"value": false}
//   - Botón de pulso -> booleano, SIEMPRE true: {"value": true}
//                       (no tiene estado; un botón solo no puede apagar)
//   - Deslizador     -> número:   {"value": 128}
// No hay ningún otro control en el panel: nada manda un String.
//
// Por eso el valor se lee con .as<bool>() o .as<int>()/.as<float>().
// Comparar contra texto (value["value"] == "true") da false ante un
// booleano JSON -- son tipos distintos para ArduinoJson -- y el actuador
// queda apagado sin un solo error a la vista.
//
// (Hasta el 24 sep 2026 el botón publicaba el texto libre de un campo
// "Mensaje a enviar" del panel; ese campo solía quedar vacío y salía al
// aire {"value":""}. Ya no existe y ningún widget lo lee.)
typedef std::function<void(JsonVariant value)> TecnovaCommandCallback;

// Pasos de la conexión con el panel, en el orden en que se recorren al
// arrancar. Se leen con getState() desde cualquier tarea.
enum TecnovaState : uint8_t
{
	TECNOVA_IDLE = 0,             // todavía no se llamó a begin()
	TECNOVA_WIFI_CONNECTING,      // esperando el WiFi (al arrancar o porque se cortó)
	TECNOVA_FETCHING_CREDENTIALS, // pidiendo las credenciales MQTT al panel (HTTPS)
	TECNOVA_CREDENTIALS_REJECTED, // el panel respondió que el dId o el password no valen (HTTP 401/403/404)
	TECNOVA_SERVER_UNAVAILABLE,   // el pedido falló por otra causa: red, certificado, error del servidor o JSON inválido
	TECNOVA_MQTT_CONNECTING,      // con credenciales; esperando que el broker acepte la sesión
	TECNOVA_CONNECTED             // sesión MQTT activa: se publica y llegan comandos
};

class TecnovaIoT
{
public:
	// deviceId / devicePassword: los mismos datos que se ven en
	// "Dispositivos" dentro del panel de Tecnova.
	// credentialsJsonCapacity: bytes reservados temporalmente para parsear
	// la respuesta del webhook (bytes de ArduinoJson, no de RAM total) --
	// solo hace falta subirlo si tu dispositivo tiene muchísimas variables
	// configuradas en el panel.
	TecnovaIoT(const String &deviceId, const String &devicePassword, size_t credentialsJsonCapacity = 4096);

	// Registra qué hacer cuando llega un comando para la variable llamada
	// "variableName" (el nombre configurado en el panel para esa variable,
	// no su id interno). Hay que llamarlo ANTES de begin().
	//
	// EN EL PANEL conviene que esa variable esté marcada como "El panel la
	// acciona" (es la pregunta "¿Qué hace esta variable?" del formulario
	// de Variables). Si quedó como "El equipo la mide" el comando llega
	// igual -- el panel deja ponerle un control y esta librería no mira el
	// tipo para despachar el callback -- pero esa variable no va a poder
	// usarse en Automatizaciones, y la lista de Variables le va a mostrar
	// una "frecuencia de envío" que en un actuador no significa nada.
	//
	// El callback NO corre en loop(): corre en la tarea que atiende el
	// MQTT. No uses delay() ni lazos largos adentro (ver la nota de
	// _mutex, más abajo).
	//
	// El valor llega tipado según el control -- ver el comentario de
	// TecnovaCommandCallback, más arriba.
	void onCommand(const String &variableName, TecnovaCommandCallback callback);

	// Conecta WiFi (si todavía no está conectado), pide las credenciales
	// MQTT al webhook del dispositivo, y abre la conexión MQTT. Hace cosas
	// distintas según setAutoRestart():
	//
	//   - true (por defecto): es bloqueante. Si no logra conectar el WiFi o
	//     el webhook falla, reinicia el ESP32 y reintenta desde cero (mismo
	//     comportamiento validado en producción). Devuelve true si terminó
	//     de arrancar la conexión MQTT (no espera a que esté conectada --
	//     eso es asíncrono, usar isConnected() para saberlo).
	//   - false: no espera nada. Guarda una copia propia del SSID y la
	//     contraseña, deja al WiFi conectándose y vuelve enseguida con true;
	//     el resto (credenciales, MQTT) lo hace loop() de a pasos. Si
	//     wifiSsid viene vacío, usa la red que el ESP32 ya tenga guardada.
	//     Devuelve false solo si begin() ya se había llamado antes.
	bool begin(const char *wifiSsid, const char *wifiPassword);

	// Hay que llamarlo en cada vuelta de loop() (o de la tarea donde corra
	// la librería). Publica automáticamente las variables que ya cumplieron
	// su intervalo de envío (variableSendFreq configurado en el panel) y los
	// pedidos de sendNow(). Qué hace ante un corte depende de
	// setAutoRestart():
	//
	//   - true (por defecto): si se corta la sesión MQTT, esp-mqtt la
	//     reintenta solo, y si pasan 30 s sin volver se piden credenciales
	//     de nuevo (si el panel no las entrega, reinicia). Si se corta el
	//     WiFi NO lo reconecta: espera 15 s y reinicia el ESP32, que es la
	//     forma más simple de empezar de cero en un sensor suelto.
	//   - false: nunca reinicia ni usa delay(). Recorre los pasos de
	//     getState() -- esperar el WiFi, pedir credenciales, esperar al
	//     broker -- y reintenta solo lo que falle, cada vez más espaciado.
	//     Casi siempre vuelve enseguida; lo único que tarda es el pedido
	//     HTTPS de credenciales (1 a 3 s lo normal).
	void loop();

	// Actualiza el valor de una variable -- se publica solo, en su próximo
	// ciclo, respetando el intervalo configurado en el panel para esa
	// variable. "save" indica si el backend debe guardar este valor en el
	// historial. Devuelve false si "variableName" no existe entre las
	// variables que el panel devolvió para este dispositivo (la
	// comparación NO distingue mayúsculas de minúsculas -- ver
	// _findVariableIndexByName() -- pero el resto del texto sí tiene que
	// ser idéntico: typos, tildes y espacios de más importan).
	//
	// SOLO SIRVE EN VARIABLES DE ENTRADA ("El equipo la mide"). Sobre una
	// de salida ("El panel la acciona") devuelve true y NO publica nunca
	// -- esas se reciben con onCommand(), ver _publishDueVariables(). La
	// librería lo avisa por el monitor serie la primera vez. Si querés que
	// el equipo informe en qué estado quedó de verdad un actuador, creá en
	// el panel una segunda variable de entrada y publicá esa.
	bool setValue(const String &variableName, JsonVariant value, bool save = false);
	bool setValue(const String &variableName, float value, bool save = false);
	bool setValue(const String &variableName, int value, bool save = false);
	bool setValue(const String &variableName, bool value, bool save = false);
	bool setValue(const String &variableName, const String &value, bool save = false);

	// true si la sesión MQTT está activa ahora mismo.
	bool isConnected() const;

	// Debug: imprime una tabla con el estado de cada variable (nombre, id,
	// tipo, mensajes procesados, último valor) y la RAM libre. No afecta la
	// lógica del dispositivo. Se puede llamar en cada loop() sin problema
	// -- tiene un throttle interno, no imprime más seguido que cada 2s.
	void printStats(Stream &out = Serial);

	// ---- Consumo de energía ----
	//
	// MQTT funciona por "empuje" (push): el broker manda el mensaje apenas
	// alguien publica, no hay forma de "pedirlo" después. Eso divide a los
	// dispositivos en dos familias, con estrategias de ahorro distintas:
	//
	//   - Los que SOLO publican (sensores) pueden dormir profundo entre
	//     lecturas -- no importa que estén "sordos" un rato, nadie les va
	//     a mandar nada. Usar deepSleepSeconds().
	//   - Los que RECIBEN comandos (actuadores) o son MIXTOS no pueden
	//     dormir profundo sin más: si les llega un comando mientras están
	//     dormidos, se pierde (esta librería usa QoS 0, sin cola en el
	//     broker). Usar enablePowerSave() en su lugar -- ahorra bastante
	//     menos, pero el dispositivo sigue alcanzable en todo momento.

	// Reduce el consumo del radio WiFi manteniendo la sesión MQTT viva --
	// para dispositivos que reciben comandos (onCommand) o son mixtos, y
	// por eso no pueden usar deepSleepSeconds(). El ahorro es más modesto
	// que un deep sleep, pero el dispositivo sigue recibiendo mensajes en
	// todo momento (con algo más de latencia). Llamar después de begin().
	void enablePowerSave();

	// Le da tiempo a lo que esté pendiente de publicarse para salir
	// realmente por la red, y apaga el ESP32 en modo deep sleep durante
	// "seconds" segundos. SOLO para dispositivos que nunca necesitan
	// recibir un comando (si este dispositivo tiene variables "output"
	// registradas con onCommand(), no uses esto -- ver la nota de arriba).
	// Al despertar, el ESP32 arranca de cero (vuelve a correr setup()); no
	// hay "vuelve del sleep", es indistinguible de un reset.
	void deepSleepSeconds(uint64_t seconds);

	// ---- Equipos con pantalla (o cualquier loop() que no puede esperar) ----
	// Ver "Dispositivos con pantalla" en el README y examples/NetworkTask.

	// true (por defecto): el comportamiento de siempre. Si el WiFi no conecta
	// o se corta, o el panel no entrega credenciales, la librería espera unos
	// segundos y reinicia el ESP32 para empezar de cero: lo más simple y
	// robusto para un sensor suelto.
	// false: begin() no espera nada (guarda una copia de los datos y vuelve) y
	// loop() hace la conexión de a pasos (ver getState()), reintentando solo
	// lo que falle -- WiFi, credenciales, MQTT -- cada vez más espaciado y SIN
	// reiniciar nunca. Lo único que puede tardar es el pedido HTTPS de
	// credenciales (1 a 3 s lo normal). Pensado para equipos con pantalla,
	// donde un reinicio se ve como un apagón: llamá a begin() y loop() desde
	// una tarea propia de FreeRTOS. En este modo la sesión MQTT usa un
	// keepalive de 30 s (en vez de 120): si se corta Internet con el WiFi
	// andando, se nota en menos de un minuto.
	// Llamalo ANTES de begin(); después no tiene efecto (avisa por serie).
	void setAutoRestart(bool enabled);

	// En qué paso está la conexión. Se puede llamar desde CUALQUIER tarea (por
	// ejemplo, la que dibuja la pantalla): solo lee dos variables, no toma
	// ningún candado ni espera a la red. Funciona en los dos modos.
	TecnovaState getState() const;

	// El estado en texto, sin tildes: "sin iniciar", "conectando WiFi",
	// "pidiendo credenciales", "credenciales rechazadas", "servidor no
	// disponible", "conectando MQTT", "conectado" ("desconocido" si no vale).
	static const char *stateName(TecnovaState state);

	// Publica YA el último valor que le diste a la variable con setValue(), sin
	// esperar su frecuencia de envío: para controles que alguien acaba de tocar
	// en una pantalla. No publica adentro de la llamada: anota el pedido y lo
	// cumple loop() en su próxima vuelta, así que nunca traba a quien lo llama
	// y se puede llamar desde cualquier tarea (incluso desde un onCommand()).
	// Entre dos envíos de la misma variable pasan al menos 250 ms: si la llamás
	// muchas veces seguidas (un deslizador que se arrastra) los valores
	// intermedios se saltean, pero el ÚLTIMO siempre sale. Si la conexión se
	// cae (aunque sea justo en el envío), el pedido queda en pie y sale apenas
	// vuelva la sesión MQTT. Ojo: eso vale entero con setAutoRestart(false).
	// En el modo por defecto, un corte de WiFi reinicia el ESP32, y 30 s sin
	// MQTT hacen que se vuelvan a pedir las credenciales, que rearma la lista
	// de variables: en los dos casos el pedido y el último valor se pierden
	// (hay que volver a llamar a setValue()).
	// Devuelve false si la variable no existe (o todavía no llegaron las
	// credenciales) o si es de salida ("El panel la acciona"; avisa una vez).
	bool sendNow(const String &variableName);

	// ---- Actualizar el firmware por WiFi (OTA) ----
	// Ver "Actualizar por WiFi (OTA)" en el README y examples/OTAUpdate.
	//
	// Deja al equipo listo para recibir un firmware nuevo por la red local,
	// sin cable: desde PlatformIO (upload_protocol = espota) o desde el IDE
	// de Arduino, donde aparece como un puerto de red. La primera vez se
	// carga por USB, como siempre. Hay que estar en la misma red WiFi que el
	// equipo.
	//
	// - Clave: si no le pasás una, usa el password del dispositivo (el de
	//   "Dispositivos" en el panel), que ya es distinto en cada equipo y no
	//   hay que escribir en ningún lado. Sin clave no se habilita: cualquiera
	//   conectado al mismo WiFi podría cargarle otro programa.
	// - Nombre en la red: "tecnova-" y los últimos 6 dígitos de la MAC (por
	//   ejemplo tecnova-a1b2c3.local), salvo que le pases otro. Al conectar
	//   el WiFi se imprime por serie junto con la IP.
	//
	// Llamalo una vez, antes o después de begin(); se atiende adentro de
	// loop(), en los dos modos. Mientras llega el firmware (10 a 30 s)
	// loop() no vuelve; al terminar, el ESP32 se reinicia con el programa
	// nuevo. Si la carga se corta a mitad, sigue con el anterior: el nuevo
	// se escribe en otra zona de la memoria y recién se usa si llegó entero.
	// Necesita una tabla de particiones con dos zonas de programa (la de
	// fábrica las tiene; ver el README si tu firmware es grande).
	//
	// Si nunca lo llamás, no ocupa nada: vive en TecnovaOTA.cpp, y el linker
	// no trae ese archivo (ni ArduinoOTA ni mDNS) si nadie usa enableOTA().
	void enableOTA(const char *password = nullptr, const char *hostname = nullptr);

private:
	struct Variable
	{
		String id;             // id interno (el que se usa en los topics MQTT)
		String fullName;       // nombre legible (la clave que usan setValue()/onCommand())
		// "input"  = el equipo la mide  -> se publica con setValue()
		// "output" = el panel la acciona -> se recibe con onCommand(), y
		//            NO se publica nunca (ver _publishDueVariables()).
		// Son los dos valores que el panel guarda para la pregunta
		// "¿Qué hace esta variable?" del formulario de Variables.
		String type;
		unsigned long sendFreqMs;
		unsigned long lastSendMs;
		String lastPayloadJson; // último valor, ya serializado (ej {"value":1,"save":0})
		unsigned long counter;  // mensajes procesados (recibidos o enviados) para esta variable
		// Para no repetir el aviso de "setValue() (o sendNow()) sobre una
		// variable de salida" en cada vuelta de loop(): se imprime una sola vez por
		// variable, si no inundaría el monitor serie. Vive acá adentro, y
		// _fetchCredentials() reconstruye las Variables, así que el aviso
		// vuelve a salir una vez más si se vuelven a pedir credenciales
		// (algo que pasa solo tras 30 s sin MQTT). Es lo que se quiere: el
		// error sigue ahí y conviene recordarlo, pero sin repetirlo 20
		// veces por segundo.
		bool warnedOutputSetValue;
		TecnovaCommandCallback callback;
		bool sendRequested; // sendNow(): publicar apenas pasen 250 ms desde el último envío
	};

	// Cómo terminó un pedido de credenciales al webhook. Se distingue el
	// rechazo (el panel dice que el dId o el password no valen) del resto de
	// las fallas porque en el modo sin reinicio se reintentan distinto: un
	// rechazo no se arregla solo, así que se pregunta mucho menos seguido.
	enum FetchResult : uint8_t
	{
		FETCH_OK,
		FETCH_REJECTED,
		FETCH_FAILED
	};

	String _deviceId;
	String _devicePassword;
	size_t _credentialsJsonCapacity;

	String _mqttUsername;
	String _mqttPassword;
	String _topicPrefix; // "<userId>/<dId>/", tal cual lo devuelve el webhook
	String _subscribeTopic;

	std::vector<Variable> _variables;
	// callbacks de onCommand() registrados antes de begin(), pendientes de
	// asociar a una Variable real una vez que _fetchCredentials() trae la
	// lista de variables del panel (ahí recién se sabe qué variables existen).
	std::vector<std::pair<String, TecnovaCommandCallback>> _pendingCallbacks;
	SemaphoreHandle_t _mutex;

	esp_mqtt_client_handle_t _mqttClient;
	volatile bool _mqttConnected;
	unsigned long _mqttDisconnectedSinceMs; // 0 = nunca se conectó todavía

	String _lastReceivedTopic;
	String _lastReceivedMsg;
	unsigned long _lastStatsMs; // throttle interno de printStats(), independiente de cuánto la llame el usuario

	// Modo por defecto: se usan igual que en la 1.4.0 (apuntan a lo que
	// recibió begin()).
	const char *_wifiSsid;
	const char *_wifiPassword;

	// ---- Estado de la conexión (ver setAutoRestart() y getState()) ----
	// Quién escribe cada cosa está explicado al principio del .cpp
	// ("REGLAS ENTRE TAREAS").
	bool _autoRestart;               // true = comportamiento de la 1.4.0
	volatile uint8_t _state;         // un TecnovaState; lo escribe SOLO la tarea de begin()/loop()
	String _wifiSsidCopy;            // modo sin reinicio: copias propias (los punteros de la
	String _wifiPasswordCopy;        // 1.4.0 pueden apuntar a Strings ya destruidos)
	unsigned long _stateSinceMs;     // desde cuándo se espera al broker (MQTT_CONNECTING)
	unsigned long _wifiLostAtMs;     // cuándo se cortó el WiFi
	unsigned long _wifiKickAtMs;     // último empujón al WiFi...
	unsigned long _wifiKickEveryMs;  // ...y cada cuánto el próximo
	bool _mqttDropped;               // en este corte ya se pidió cerrar la sesión MQTT vieja
	unsigned long _fetchGateStartMs; // espera anti-tormenta del webhook: desde cuándo...
	unsigned long _fetchGateMs;      // ...y cuánto
	unsigned long _fetchBackoffMs;   // base de la espera: se duplica en cada pedido sin sesión MQTT
	uint8_t _waitState;              // qué mostrar mientras la espera no venció (TecnovaState)
	volatile bool _mqttAuthRefused;  // el broker rechazó usuario/clave (CONNACK 4 o 5)

	// La atención de la OTA, que arma enableOTA() (TecnovaOTA.cpp); nullptr =
	// sin OTA. Es un puntero a función, y no una llamada directa, para que
	// este archivo no dependa de TecnovaOTA.cpp: así el linker solo lo trae
	// si el proyecto llama a enableOTA().
	void (*_otaLoop)();

	bool _connectWifi();
	FetchResult _fetchCredentials(); // antes devolvía bool
	bool _beginNoRestart(const char *wifiSsid, const char *wifiPassword);
	void _loopNoRestart();
	void _fetchIfAllowed();
	void _beginWifi();
	void _setState(TecnovaState state);
	void _startMqtt();
	void _stopMqtt();
	void _publishDueVariables();
	void _handleIncomingMessage(const String &topic, const String &payload);
	int _findVariableIndexByName(const String &variableName) const; // requiere el mutex ya tomado
	int _findVariableIndexById(const String &variableId) const;     // requiere el mutex ya tomado
	bool _setValueByName(const String &variableName, const String &payloadJson);

	static void _staticMqttEventHandler(void *handlerArgs, esp_event_base_t base, int32_t eventId, void *eventData);
	void _handleMqttEvent(esp_mqtt_event_handle_t event);
};

#endif
