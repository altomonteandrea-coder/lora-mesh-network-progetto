import csv
from datetime import datetime, timedelta

PERIODO = 16
SOGLIA_BUCO = 24
MINUTI_BLOCCO = 15


arrivi = []
with open("lora_mesh_data.csv", newline="") as f:
    for riga in csv.DictReader(f):
        if riga["node_id"] == "3":
            arrivi.append(datetime.fromisoformat(riga["timestamp_utc"]))


blocchi = []
with open("t1_blocchi.csv", newline="") as f:
    for riga in csv.DictReader(f):
        blocchi.append((riga["blocco"], riga["comando"], datetime.fromisoformat(riga["timestamp_utc"])))

blocchi = blocchi[-4:]

print("blocco  comando   arrivi  attesi  persi%  buchi  max intervallo (s)")

for i in range(len(blocchi)):
    numero, comando, inizio = blocchi[i]
    if i + 1 < len(blocchi):
        fine = blocchi[i + 1][2]
    else:
        fine = inizio + timedelta(minutes=MINUTI_BLOCCO)

    nel_blocco = [t for t in arrivi if inizio <= t < fine]
    attesi = (fine - inizio).total_seconds() / PERIODO
    persi = 100 * (1 - len(nel_blocco) / attesi)

    buchi = 0
    massimo = 0
    for j in range(1, len(nel_blocco)):
        dt = (nel_blocco[j] - nel_blocco[j - 1]).total_seconds()
        if dt > SOGLIA_BUCO:
            buchi += 1
        if dt > massimo:
            massimo = dt

    print(f"{numero:<7} {comando:<9} {len(nel_blocco):<7} {attesi:<7.0f} {persi:<7.1f} {buchi:<6} {massimo:.1f}")
