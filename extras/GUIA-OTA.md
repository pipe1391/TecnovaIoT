# Guía: cargar programas por WiFi (OTA) en tu equipo Tecnova

Para quien ya tiene un ESP32 funcionando con la librería TecnovaIoT y quiere
cargarle programas nuevos sin ir hasta el equipo con el cable USB. Hace
falta la versión **1.6.0** de la librería o una más nueva.

OTA (*over the air*, "por el aire") significa cargar el programa por la red
WiFi en vez de por el cable.

## En pocas palabras

1. Agregás **una línea** a tu programa, `tecnova->enableOTA();`, y lo cargás
   **una vez por USB**, como siempre.
2. Desde ahí, cada programa nuevo se carga por WiFi, desde un computador
   conectado a **la misma red WiFi** que el equipo, con la **clave** del
   equipo.

## ¿Desde qué computadores y a qué equipos?

| Pregunta | Respuesta |
|---|---|
| ¿Solo desde mi computador? | **No.** Desde cualquier computador que esté en la misma red WiFi que el equipo, que tenga el proyecto (el código) y la clave guardada. |
| ¿Solo a un equipo? | **No.** A cada equipo que tenga `enableOTA()` en su programa. Cada uno tiene su propio nombre en la red y su propia clave. |
| ¿Desde mi casa a un equipo que está en otro lugar? | **No.** El computador y el equipo tienen que estar en la misma red. La OTA no pasa por internet ni por el panel de Tecnova. |
| ¿Cualquiera conectado al WiFi le puede cambiar el programa? | **No**, sin la clave no. La clave es el password del dispositivo en el panel. Sin clave la librería no habilita la OTA. |

## Paso 1. Preparar el equipo (una sola vez, por USB)

1. En `setup()`, justo después de `tecnova->begin(...)`, agregá:

   ```cpp
   tecnova->enableOTA();
   ```

2. Elegí la tabla de memoria con dos zonas de programa de 1.9 MB. La OTA
   necesita lugar para dos programas a la vez: el que está corriendo y el
   que llega.
   - **PlatformIO:** en `platformio.ini`, agregá
     `board_build.partitions = min_spiffs.csv`
   - **IDE de Arduino:** Herramientas > Partition Scheme > *Minimal SPIFFS*

3. Cargá el programa **por USB**, como siempre. El WiFi y las credenciales
   que guardó el portal no se borran.

Un ejemplo completo: [`examples/OTAUpdate`](../examples/OTAUpdate/OTAUpdate.ino).

## Paso 2. ¿Cómo sé que el equipo está listo?

**En el Monitor Serie.** Cuando el equipo se conecta al WiFi aparece:

```
[TecnovaOTA] Listo para recibir firmware por WiFi: tecnova-a1b2c3.local (IP 192.168.1.50)
```

Anotá el nombre (`tecnova-a1b2c3.local`) o la IP: es la dirección del
equipo. El nombre es `tecnova-` y los últimos 6 dígitos de la MAC del
equipo, así que nunca se repite.

Si esa línea no aparece, el programa que tiene el equipo no llama a
`enableOTA()`, o usa una librería anterior a la 1.6.0: hay que cargarlo
una vez por USB (Paso 1).

**En el IDE de Arduino,** el equipo aparece en Herramientas > Puerto como
un puerto de red (`tecnova-a1b2c3`).

**Desde cualquier computador de la red,** en PowerShell:

```powershell
ping tecnova-a1b2c3.local
```

Si responde, el equipo está encendido y en tu misma red. (El `ping` no
dice si tiene `enableOTA()`; eso lo dice el Monitor Serie).

## Paso 3. Guardar la clave en el computador (una vez en cada computador)

La clave es el **password del dispositivo** en el panel de Tecnova
(Dispositivos). Es la misma que se escribe en el portal del equipo junto
con el dId.

Se guarda en el computador y **no** en el proyecto, para que no termine
publicada en GitHub o en una carpeta compartida.

**Windows:** abrí PowerShell (no hace falta como administrador), cambiá
el texto por la clave **dejando las comillas simples** y apretá Enter:

```powershell
setx TECNOVA_OTA_CLAVE 'el-password-del-dispositivo'
```

Tiene que responder `CORRECTO: se guardó el valor especificado.` Después
cerrá **todas** las ventanas de VS Code y volvé a abrirlo: las variables
nuevas se leen al abrir el programa. Van comillas simples porque, con
dobles, PowerShell cambia los `$` que tenga la clave sin avisar.

**macOS o Linux:** agregá esta línea al final de `~/.zshrc` (macOS) o de
`~/.bashrc` (Linux) y abrí una terminal nueva:

```bash
export TECNOVA_OTA_CLAVE='el-password-del-dispositivo'
```

Con el IDE de Arduino este paso no hace falta: la clave se pide al subir.

## Paso 4. Subir el programa por WiFi

### Desde PlatformIO

1. Agregá al final de tu `platformio.ini`:

   ```ini
   [env:ota]
   extends = env:esp32dev                ; el nombre de tu entorno de siempre
   upload_protocol = espota
   upload_port = tecnova-a1b2c3.local    ; el nombre del Paso 2 (o la IP)
   upload_flags =
       --auth=${sysenv.TECNOVA_OTA_CLAVE}
       --host_port=3233
   ```

2. Mirá la barra azul de abajo de VS Code: al lado del ícono del enchufe
   tiene que decir **Auto**. Si dice un puerto (por ejemplo `COM9`), hacé
   clic ahí y elegí **Auto**. Si no, PlatformIO le agrega ese puerto a la
   carga (`--upload-port COM9`), que reemplaza la dirección del equipo, y
   la carga falla.

3. En el ícono de PlatformIO, en la barra de la izquierda de VS Code:
   **PROJECT TASKS > ota > General > Upload**.

4. Funcionó si al final dice:

   ```
   Authenticating...OK
   Uploading: [============================================================] 100% Done...
   Success
   ```

   El equipo se reinicia solo con el programa nuevo. Mientras llega (unos
   segundos, o un par de minutos si la señal es débil) el equipo deja de
   medir, y lo que tenía en la memoria RAM (contadores, promedios) se
   pierde, igual que en cualquier reinicio.

Para volver a cargar por cable, usá el **Upload** del entorno de siempre
(`esp32dev`).

### Desde el IDE de Arduino

1. Herramientas > Puerto > elegí `tecnova-a1b2c3`, en la lista de puertos
   de red.
2. Apretá Subir (la flecha). Cuando pida la clave, escribí el password del
   dispositivo.

## Varios equipos

Cada equipo tiene su propio nombre y su propia clave. En PlatformIO, armá
un entorno por equipo, cada uno con su variable para la clave:

```ini
[env:ota-norte]
extends = env:esp32dev
upload_protocol = espota
upload_port = tecnova-a1b2c3.local
upload_flags =
    --auth=${sysenv.CLAVE_NORTE}
    --host_port=3233

[env:ota-sur]
extends = env:esp32dev
upload_protocol = espota
upload_port = tecnova-d4e5f6.local
upload_flags =
    --auth=${sysenv.CLAVE_SUR}
    --host_port=3233
```

y guardá cada clave con su nombre: `setx CLAVE_NORTE '...'` y
`setx CLAVE_SUR '...'`.

Para que los nombres se entiendan mejor, podés elegirlos vos:
`tecnova->enableOTA(nullptr, "estacion-norte");` hace que el equipo se
llame `estacion-norte.local`.

**Ojo:** la OTA carga el programa que le mandes. Fijate de mandarle a cada
equipo el programa que le corresponde.

## Desde otro computador

Se puede, si ese computador:

1. Está conectado a la **misma red WiFi** que el equipo.
2. Tiene el **proyecto** (copialo, o bajalo de git).
3. Tiene la **clave guardada** (Paso 3, en ese computador).

En Windows, la primera vez que suba puede aparecer un aviso del Firewall
para Python: apretá **Permitir** (si pregunta por redes públicas,
marcalas también).

## Si algo falla

| Lo que ves | Qué significa | Qué hacer |
|---|---|---|
| `Host COM9 Not Found` (o la primera línea de la terminal termina en `--upload-port COM9`) | En la barra azul de abajo quedó elegido un puerto USB, y PlatformIO lo usa en vez de la dirección del equipo. | Hacé clic en ese puerto, al lado del enchufe, y elegí **Auto** (Paso 4, punto 2). |
| `Host tecnova-....local Not Found` | El computador no encuentra el equipo por su nombre. | Usá la IP en vez del nombre: `upload_port = 192.168.1.50`. |
| `Sending invitation` y después `No response from the ESP` | El equipo no contesta: está apagado, en otra red WiFi, o su programa no tiene `enableOTA()`. | Revisá que esté encendido y en tu misma red. Si no tiene `enableOTA()`, cargalo una vez por USB. |
| `Authenticating...FAIL` | La clave no coincide, o la variable no existe en este computador. | Revisá el password en el panel, guardalo de nuevo (Paso 3) y reabrí VS Code. |
| `Authenticating...OK` y después `No response from device` | La clave está bien, pero el Firewall de Windows no deja que el equipo se conecte de vuelta al computador. | Aceptá el aviso del Firewall para Python. Si no aparece, ver [El Firewall de Windows](../README.md#el-firewall-de-windows). |
| `The program size ... is greater than maximum allowed` (PlatformIO) o "Sketch too big" / "Sketch demasiado grande" (Arduino) | El programa no entra en la memoria. | Tabla *Minimal SPIFFS* (Paso 1). Cambiar la tabla exige cargar una vez por USB. |
| La carga se corta a la mitad | Señal WiFi débil. | Nada se rompe: el equipo sigue con el programa anterior. Reintentá, o mejorá la señal (repetidor, antena). |

## Seguridad

- Solo se puede cargar desde la misma red WiFi que el equipo.
- La clave nunca viaja por la red tal cual: el equipo manda un desafío y
  el computador responde con un código armado con la clave.
- No escribas la clave en el código ni en `platformio.ini`: usá la
  variable del Paso 3.

Más detalles técnicos: [Actualizar por WiFi (OTA)](../README.md#actualizar-por-wifi-ota)
en el README.
