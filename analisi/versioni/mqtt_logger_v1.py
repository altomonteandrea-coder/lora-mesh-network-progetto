import csv
import os
import re
import time
from datetime import datetime, timezone

import paho.mqtt.client as mqtt


MQTT_BROKER = "test.mosquitto.org"
MQTT_PORT = 1883
MQTT_TOPIC_BASE = "unirc/iot/loramesh"
MQTT_TOPIC = f"{MQTT_TOPIC_BASE}/#"
CSV_FILE = "lora_mesh_data.csv"


TOPIC_PATTERN = re.compile(rf"^{re.escape(MQTT_TOPIC_BASE)}/node(\d+)/temperature$")


def ensure_csv_header():
    if not os.path.isfile(CSV_FILE):
        with open(CSV_FILE, "w", newline="") as f:
            writer = csv.writer(f)
            writer.writerow(["timestamp_utc", "topic", "node_id", "temperature"])
        print(f"[OK] Creato nuovo file {CSV_FILE}")
    else:
        print(f"[OK] Dati verranno aggiunti a {CSV_FILE} (già esistente)")


def on_connect(client, userdata, flags, rc, properties=None):
    if rc == 0:
        print(f"[OK] Connesso al broker {MQTT_BROKER}:{MQTT_PORT}")
        client.subscribe(MQTT_TOPIC)
        print(f"[OK] Sottoscritto a: {MQTT_TOPIC}")
        print("In ascolto... (Ctrl+C per fermare)\n")
    else:
        print(f"[ERRORE] Connessione fallita, codice: {rc}")


def on_message(client, userdata, msg):
    payload = msg.payload.decode("utf-8", errors="replace").strip()
    timestamp = datetime.now(timezone.utc).isoformat()

    match = TOPIC_PATTERN.match(msg.topic)
    node_id = match.group(1) if match else "n/d"

    print(f"[{timestamp}] topic={msg.topic} nodo={node_id} valore={payload}")

    with open(CSV_FILE, "a", newline="") as f:
        writer = csv.writer(f)
        writer.writerow([timestamp, msg.topic, node_id, payload])


def make_client():
    client_id = f"lora-logger-{int(time.time())}"
    try:

        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION1, client_id=client_id)
    except AttributeError:

        return mqtt.Client(client_id=client_id)


def main():
    ensure_csv_header()

    client = make_client()
    client.on_connect = on_connect
    client.on_message = on_message

    print(f"Connessione a {MQTT_BROKER}:{MQTT_PORT}...")
    client.connect(MQTT_BROKER, MQTT_PORT, keepalive=60)

    try:
        client.loop_forever()
    except KeyboardInterrupt:
        print(f"\nInterrotto dall'utente. Dati salvati in: {CSV_FILE}")


if __name__ == "__main__":
    main()
