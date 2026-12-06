import csv
import os
import time
from datetime import datetime, timezone

import paho.mqtt.publish as publish

BROKER = "test.mosquitto.org"
TOPIC = "unirc/iot/loramesh/gw/cmd"
MINUTI = 15
COMANDI = ["ping off", "ping on", "ping off", "ping on"]


for i, cmd in enumerate(COMANDI, 1):
    publish.single(TOPIC, cmd, hostname=BROKER)
    ora = datetime.now(timezone.utc).isoformat()
    print(ora, "blocco", i, cmd)


    nuovo = not os.path.isfile("t1_blocchi.csv")
    with open("t1_blocchi.csv", "a", newline="") as f:
        w = csv.writer(f)
        if nuovo:
            w.writerow(["timestamp_utc", "blocco", "comando"])
        w.writerow([ora, i, cmd])

    time.sleep(MINUTI * 60)

print("finito")
