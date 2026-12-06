import csv
import time
from datetime import datetime, timezone

import paho.mqtt.publish as publish

BROKER = "test.mosquitto.org"
TOPIC = "unirc/iot/loramesh/gw/cmd"
MINUTI = 60

# stessa configurazione di T0 (16 s, 3 ritrasmissioni); cambia solo il ping del gateway
f = open("t0b_blocchi.csv", "a", newline="")
scrivi = csv.writer(f)
if f.tell() == 0:
    scrivi.writerow(["comando", "timestamp_utc"])

publish.single(TOPIC, "ping off", hostname=BROKER)
ora = datetime.now(timezone.utc)
scrivi.writerow(["ping off", ora.isoformat()])
f.flush()
print(f"Gateway 'ping off' alle {ora.strftime('%H:%M:%S')} UTC. Durata {MINUTI} minuti.")

time.sleep(MINUTI * 60)

publish.single(TOPIC, "ping on", hostname=BROKER)
ora = datetime.now(timezone.utc)
scrivi.writerow(["ping on", ora.isoformat()])
f.close()
print(f"Gateway 'ping on' alle {ora.strftime('%H:%M:%S')} UTC. Finito.")
