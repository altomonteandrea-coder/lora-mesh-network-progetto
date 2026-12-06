import sys
from datetime import datetime
import pandas as pd
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.dates as mdates

CSV = sys.argv[1] if len(sys.argv) > 1 else "lora_mesh_data.csv"
SOGLIA_OUTLIER_C = 3.0
SOGLIA_BUCO_S = 40


FASI = [

]

df = pd.read_csv(CSV)

fuso = datetime.now().astimezone().tzinfo
df["t"] = pd.to_datetime(df["timestamp_utc"], utc=True).dt.tz_convert(fuso).dt.tz_localize(None)
df["temperature"] = pd.to_numeric(df["temperature"], errors="coerce")
df = df.dropna(subset=["temperature"]).sort_values("t")

if len(sys.argv) >= 4:
    giorno = df["t"].iloc[-1].date()
    a = pd.Timestamp(f"{giorno} {sys.argv[2]}")
    b = pd.Timestamp(f"{giorno} {sys.argv[3]}")
    df = df[(df["t"] >= a) & (df["t"] <= b)]

if df.empty:
    sys.exit("Nessun dato nel file / nella finestra scelta.")


df["med"] = df.groupby("node_id")["temperature"].transform(
    lambda x: x.rolling(5, center=True, min_periods=1).median())


df["outlier"] = ((df["temperature"] - df["med"]).abs() > SOGLIA_OUTLIER_C) | (df["temperature"] == 0.0)
anomale = df[df["outlier"]]
if not anomale.empty:
    print(f"Letture anomale (scarto > {SOGLIA_OUTLIER_C} °C dalla mediana locale, oppure 0.0 esatto): {len(anomale)}")
    for _, r in anomale.iterrows():
        print(f"   {r['t']:%H:%M:%S}  nodo {r['node_id']}  valore {r['temperature']:.1f}  (mediana locale {r['med']:.1f})")
    print("   -> contate come messaggi, escluse dalle statistiche di temperatura, segnate con una X rossa nel grafico\n")
anom_pts = anomale.copy()

fig, ax = plt.subplots(figsize=(11, 5))
print(f"File: {CSV}   righe valide: {len(df)}\n")

for nodo, g in df.groupby("node_id"):
    g = g.reset_index(drop=True)
    dt = g["t"].diff().dt.total_seconds().dropna()
    buchi = g.loc[dt[dt > SOGLIA_BUCO_S].index]
    durata = (g["t"].iloc[-1] - g["t"].iloc[0]).total_seconds()
    print(f"=== Nodo {nodo} ===")
    print(f"Messaggi ricevuti : {len(g)}")
    print(f"Periodo           : {g['t'].iloc[0]:%H:%M:%S} -> {g['t'].iloc[-1]:%H:%M:%S}  ({durata/60:.1f} min)")
    print(f"Intervallo medio  : {dt.mean():.1f} s   (mediana {dt.median():.1f} s, max {dt.max():.1f} s)")
    gv = g[~g["outlier"]]
    print(f"Temperatura       : min {gv['temperature'].min():.1f}  max {gv['temperature'].max():.1f}  media {gv['temperature'].mean():.2f} °C  (senza anomale)")
    attesi = durata / 16.0
    print(f"Tasso di consegna : ~{100*len(g)/(attesi+1):.0f}% (stima: {len(g)} ricevuti / ~{attesi+1:.0f} attesi a 16 s)")
    print(f"Buchi > {SOGLIA_BUCO_S} s     : {len(buchi)}")
    for i in buchi.index:
        durata_buco = dt.loc[i]
        print(f"   {g['t'].iloc[i-1]:%H:%M:%S} -> {g['t'].iloc[i]:%H:%M:%S}  ({durata_buco:.0f} s senza dati)")
        ax.axvspan(g["t"].iloc[i-1], g["t"].iloc[i], color="grey", alpha=0.25)
    print()
    ax.plot(gv["t"], gv["temperature"], marker="o", ms=3, lw=1.2, label=f"nodo {nodo}")

if not anom_pts.empty:
    ax.plot(anom_pts["t"], anom_pts["temperature"], "x", color="red", ms=9, mew=2, label="lettura anomala")

for ini, fine, nome in FASI:
    giorno = df["t"].iloc[-1].date()
    ax.axvspan(pd.Timestamp(f"{giorno} {ini}"), pd.Timestamp(f"{giorno} {fine}"),
               color="orange", alpha=0.15, label=nome)

ax.set_xlabel("Ora locale")
ax.set_ylabel("Temperatura (°C)")
ax.set_title("DHT22 -> LoRa mesh -> MQTT  (zone grigie = trasmissione mancata)")
ax.xaxis.set_major_formatter(mdates.DateFormatter("%H:%M"))
ax.grid(alpha=0.3)
ax.legend()
fig.tight_layout()
out = f"grafico_{CSV.rsplit('.',1)[0]}.png"
fig.savefig(out, dpi=150)
print(f"Grafico salvato: {out}")
