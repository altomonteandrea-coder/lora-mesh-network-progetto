import csv
import time
from datetime import datetime, timezone

MINUTI = 15


passi = [(16000, 0), (8000, 3), (8000, 0), (4000, 3), (4000, 0), (2000, 3), (2000, 0)]

f = open("stress_blocchi.csv", "a", newline="")
scrivi = csv.writer(f)
if f.tell() == 0:
    scrivi.writerow(["blocco", "periodo_ms", "retries", "timestamp_utc"])

for i, (periodo, retries) in enumerate(passi, start=1):
    print()
    print(f"Blocco {i} di {len(passi)}: periodo {periodo} ms, ritrasmissioni {retries}")
    print("Nel monitor del nodo 3 scrivi queste due righe (Invio dopo ognuna):")
    print(f"  period {periodo}")
    print(f"  retries {retries}")
    input("Quando nel monitor compare CFGCHG con i valori giusti, premi Invio qui... ")

    ora = datetime.now(timezone.utc)
    scrivi.writerow([i, periodo, retries, ora.isoformat()])
    f.flush()
    print(f"Inizio blocco {i} alle {ora.strftime('%H:%M:%S')} UTC. Durata {MINUTI} minuti.")
    time.sleep(MINUTI * 60)

ora = datetime.now(timezone.utc)
scrivi.writerow(["fine", "", "", ora.isoformat()])
f.close()
print("Finito.")
