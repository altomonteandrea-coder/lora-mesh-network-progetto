import csv
import math
from datetime import datetime, timedelta

MINUTI_BLOCCO = 15
SALTA = 60
AIRTIME = 0.103
N_SENDER = 1


arrivi = []
with open("lora_mesh_data.csv", newline="") as f:
    for riga in csv.DictReader(f):
        if riga["node_id"] == "3":
            arrivi.append(datetime.fromisoformat(riga["timestamp_utc"]))


blocchi = []
with open("stress_blocchi.csv", newline="") as f:
    for riga in csv.DictReader(f):
        blocchi.append((riga["blocco"], riga["periodo_ms"], riga["retries"], datetime.fromisoformat(riga["timestamp_utc"])))

print("blocco  periodo  retries  arrivi  attesi  persi%  buchi  max (s)  G      aloha%")

for i in range(len(blocchi)):
    numero, periodo_ms, retries, inizio = blocchi[i]
    if numero == "fine":
        continue
    periodo = int(periodo_ms) / 1000
    if i + 1 < len(blocchi):
        fine = blocchi[i + 1][3]
    else:
        fine = inizio + timedelta(minutes=MINUTI_BLOCCO)
    inizio = inizio + timedelta(seconds=SALTA)

    nel_blocco = [t for t in arrivi if inizio <= t < fine]
    attesi = (fine - inizio).total_seconds() / periodo
    persi = 100 * (1 - len(nel_blocco) / attesi)

    buchi = 0
    massimo = 0
    for j in range(1, len(nel_blocco)):
        dt = (nel_blocco[j] - nel_blocco[j - 1]).total_seconds()
        if dt > 1.5 * periodo:
            buchi += 1
        if dt > massimo:
            massimo = dt

    g = N_SENDER * AIRTIME / periodo
    aloha = 100 * (1 - math.exp(-2 * g))

    print(f"{numero:<7} {periodo_ms:<8} {retries:<8} {len(nel_blocco):<7} {attesi:<7.0f} {persi:<7.1f} {buchi:<6} {massimo:<8.1f} {g:<6.3f} {aloha:.1f}")
