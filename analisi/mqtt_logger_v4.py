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
EVENTS_FILE = "logger_eventi.csv"
HUM_FILE = "lora_mesh_umidita.csv"
LINK_FILE = "lora_mesh_link.csv"
NET_FILE = "lora_mesh_rete.csv"
OTHER_FILE = "lora_mesh_altro.csv"
KEEPALIVE_S = 30
VERBOSE = False


NODE_TOPIC = re.compile(rf"^{re.escape(MQTT_TOPIC_BASE)}/node(\d+)/(temperature|humidity|link)$")
GW_TOPIC = re.compile(rf"^{re.escape(MQTT_TOPIC_BASE)}/gw/(routes|status|cmd)$")


def now_utc():
    return datetime.now(timezone.utc).isoformat()


def append_row(path, header, row):
    new = not os.path.isfile(path)
    with open(path, "a", newline="") as f:
        w = csv.writer(f)
        if new:
            w.writerow(header)
        w.writerow(row)


def log_event(evento, dettaglio=""):
    ts = now_utc()
    print(f"[{ts}] EVENTO {evento} {dettaglio}")
    append_row(EVENTS_FILE, ["timestamp_utc", "evento", "dettaglio"], [ts, evento, dettaglio])


def ensure_csv_header():
    if not os.path.isfile(CSV_FILE):
        with open(CSV_FILE, "w", newline="") as f:
            csv.writer(f).writerow(["timestamp_utc", "topic", "node_id", "temperature"])
        print(f"[OK] Creato nuovo file {CSV_FILE}")
    else:
        print(f"[OK] Dati verranno aggiunti a {CSV_FILE} (gia' esistente)")


def on_connect(client, userdata, flags, rc, properties=None):
    if rc == 0:
        log_event("connesso", f"{MQTT_BROKER}:{MQTT_PORT}")
        client.subscribe(MQTT_TOPIC)
        print(f"[OK] Sottoscritto a: {MQTT_TOPIC}")
        print("In ascolto... (Ctrl+C per fermare)\n")
    else:
        log_event("connessione_fallita", f"rc={rc}")


def on_disconnect(client, userdata, rc, properties=None):
    log_event("disconnesso", f"rc={rc} (0 = richiesta dal client, altro = caduta)")


def on_log(client, userdata, level, buf):
    if VERBOSE:
        print(f"   [paho] {buf}")


def on_message(client, userdata, msg):
    payload = msg.payload.decode("utf-8", errors="replace").strip()
    ts = now_utc()
    m = NODE_TOPIC.match(msg.topic)
    g = GW_TOPIC.match(msg.topic)
    print(f"[{ts}] topic={msg.topic} valore={payload}")
    if m:
        node_id, misura = m.group(1), m.group(2)
        if misura == "humidity":
            append_row(HUM_FILE, ["timestamp_utc", "topic", "node_id", "humidity"],
                       [ts, msg.topic, node_id, payload])
        elif misura == "link":
            parts = (payload.split(",") + ["", "", "", ""])[:4]
            append_row(LINK_FILE,
                       ["timestamp_utc", "node_id", "rssi", "snr", "ultimo_hop", "next_hop_dichiarato"],
                       [ts, node_id] + parts)
        else:
            append_row(CSV_FILE, ["timestamp_utc", "topic", "node_id", "temperature"],
                       [ts, msg.topic, node_id, payload])
    elif g:
        append_row(NET_FILE, ["timestamp_utc", "tipo", "valore"], [ts, g.group(1), payload])
    else:
        append_row(OTHER_FILE, ["timestamp_utc", "topic", "valore"], [ts, msg.topic, payload])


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
    client.on_disconnect = on_disconnect
    client.on_message = on_message
    client.on_log = on_log
    client.reconnect_delay_set(min_delay=1, max_delay=15)

    log_event("avvio", f"tentativo di connessione a {MQTT_BROKER}:{MQTT_PORT}")
    client.connect_async(MQTT_BROKER, MQTT_PORT, keepalive=KEEPALIVE_S)
    try:
        client.loop_forever(retry_first_connection=True)
    except KeyboardInterrupt:
        log_event("stop_utente")
        print(f"\nInterrotto dall'utente. Dati salvati in: {CSV_FILE}")


if __name__ == "__main__":
    main()
