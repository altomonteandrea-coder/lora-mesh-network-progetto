import re, math, bisect, sys
from datetime import datetime, timedelta, timezone
import numpy as np
import matplotlib; matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.colors import Normalize
exec(open('basemap.py').read())   # definisce D, base, ...

TZ = timezone(timedelta(hours=2))
HOME = (38.18252847, 15.64611909)
la0, lo0, px0, py0 = 38.182838, 15.646376, 1177, 285
la1, lo1, px1, py1 = 38.1721863, 15.6398262, 866, 925
kx = (px1-px0)/(lo1-lo0); ky = (py1-py0)/(la1-la0)
def xy(la, lo): return (px0+(lo-lo0)*kx, py0+(la-la0)*ky)
def dist(a, b): return math.hypot((a[0]-b[0])*111320, (a[1]-b[1])*111320*math.cos(math.radians(38.18)))
ppm = abs(ky)/111320

RUNS = {
 'SF7': dict(day=(2026,10,23), gpx="c899499e-20261023-191200_-_Test_2310_lora_limoneto_primo_test.gpx",
             log="e47e16bc-device-monitor-261023-190743.log", snrlim=-7.5, date='23 ottobre'),
 'SF9': dict(day=(2026,10,24), gpx="a37d30bd-20261024-150839_-_Test_2_sf9_limoneto.gpx",
             log="1a7e4abd-device-monitor-261024-150553.log", snrlim=-12.5, date='24 ottobre'),
 'SF12': dict(day=(2026,10,24), gpx="f1ee8660-20261024-155154_-_Test_3_sf12_secondo_test_24_10.gpx",
             log="a2f79304-device-monitor-261024-154904.log", snrlim=-20.0, date='24 ottobre'),
}
STOPS = {'Lido': (38.1794355, 15.641907), 'Parcheggio': (38.176850, 15.641122), 'Limoneto': (38.1712698, 15.6401904)}

def load(name):
    r = RUNS[name]
    g = open(D+r['gpx']).read(); tr = []
    for la, lo, bb in re.findall(r'<trkpt lat="([\d.\-]+)" lon="([\d.\-]+)">(.*?)</trkpt>', g, re.S):
        t = datetime.fromisoformat(re.search(r'<time>(.*?)</time>', bb).group(1).replace('Z', '+00:00'))
        tr.append((t.timestamp(), float(la), float(lo)))
    ts = np.array([p[0] for p in tr])
    dd = np.array([dist(HOME, (p[1], p[2])) for p in tr])
    rx = []
    y, mo, d = r['day']
    for l in open(D+r['log']):
        m = re.match(r'(\d\d):(\d\d):(\d\d)\.(\d+) > RX,(\d+),(\d+),(\d+),(-?\d+),(-?\d+),(\d)', l)
        if m:
            h, mi, s, ms = map(int, m.groups()[:4])
            t = datetime(y, mo, d, h, mi, s, tzinfo=TZ).timestamp()+ms/1000
            rx.append((t, int(m.group(8)), int(m.group(9)), int(m.group(10))))
    return tr, ts, dd, rx

def analyse(name):
    tr, ts, dd, rx = load(name)
    out = np.where(dd > 60)[0]
    t_dep, t_arr = ts[out[0]], ts[out[-1]]
    def at(t):
        i = min(max(np.searchsorted(ts, t), 0), len(ts)-1)
        if i > 0 and abs(ts[i-1]-t) < abs(ts[i]-t): i -= 1
        return i, abs(ts[i]-t)
    good = []   # (t, dist, rssi, snr, ok, idx)
    for t, rs, sn, ok in rx:
        if t < t_dep-30 or t > t_arr+30: continue
        i, dt = at(t)
        if dt > 8: continue
        good.append((t, dd[i], rs, sn, ok, i))
    data = [g for g in good if g[4] == 1]
    # slot di 20 s: ricevuto se almeno un pacchetto con dati entro +-10 s
    dt_med = np.median(np.diff([g[0] for g in data])) if len(data) > 2 else 20.0
    slots = []
    t = t_dep
    dts = np.array([g[0] for g in data])
    while t <= t_arr:
        got = np.any(np.abs(dts-t) <= 10)
        i, _ = at(t)
        slots.append((t, dd[i], got, i))
        t += 20.0
    far_i = int(np.argmax(dd[(ts >= t_dep) & (ts <= t_arr)])) + int(np.where(ts >= t_dep)[0][0])
    return dict(name=name, tr=tr, ts=ts, dd=dd, rx=good, data=data, slots=slots, t_dep=t_dep, t_arr=t_arr,
                t_far=ts[far_i], dmax_track=dd[far_i], dt_med=dt_med)

def make(name, show=False):
    A = analyse(name); r = RUNS[name]
    ts, dd = A['ts'], A['dd']
    sel = (ts >= A['t_dep']-20) & (ts <= A['t_arr']+20)
    pts = np.array([xy(p[1], p[2]) for p in A['tr']])
    cmap = plt.get_cmap('RdYlGn'); norm = Normalize(-20, 12)

    fig = plt.figure(figsize=(13, 7.6))
    ax = fig.add_axes([0.01, 0.05, 0.43, 0.86])
    ax.imshow(base, extent=(0, base.shape[1], base.shape[0], 0))
    ax.plot(pts[sel, 0], pts[sel, 1], color='#444', lw=2.2, zorder=3)
    th = np.linspace(0, 2*np.pi, 400)
    for rr, ang in ((500, 2.40), (750, 2.25), (1000, 2.12)):
        ax.plot(px0+rr*ppm*np.cos(th), py0+rr*ppm*np.sin(th), ls=(0, (4, 4)), color='#222', lw=1, alpha=.7, zorder=2)
        ax.text(px0+rr*ppm*np.cos(ang), py0+rr*ppm*np.sin(ang), f'{rr} m', fontsize=8.5, color='#222', fontweight='bold',
                ha='center', va='center', zorder=6, bbox=dict(fc='white', alpha=.85, pad=1.2, lw=0))
    # pacchetti persi
    lost = [s for s in A['slots'] if not s[2]]
    if lost:
        lp = np.array([pts[s[3]] for s in lost])
        ax.scatter(lp[:, 0], lp[:, 1], marker='x', s=26, c='#555', linewidths=1.2, zorder=5, label='pacchetto atteso e perso')
    # ricevuti
    d_ = A['data']
    rp = np.array([pts[g[5]] for g in d_]); sn = np.array([g[3] for g in d_])
    sc = ax.scatter(rp[:, 0], rp[:, 1], c=sn, cmap=cmap, norm=norm, s=40, edgecolor='#222', linewidths=.5, zorder=6, label='pacchetto con dati ricevuto')
    # soste
    for nm, (la, lo) in STOPS.items():
        p = xy(la, lo); d = dist(HOME, (la, lo))
        ax.scatter(*p, marker='D', s=55, c='#1f4e9c', edgecolor='white', linewidth=1.3, zorder=8)
        ax.annotate(f'{nm}\n{d:.0f} m', p, xytext=(p[0]+38, p[1]+4), fontsize=8.5, fontweight='bold', color='white', va='center', zorder=9,
                    bbox=dict(fc='#1f4e9c', ec='none', pad=2, alpha=.92))
    ax.scatter(px0, py0, marker='s', s=130, c='#b00020', edgecolor='white', linewidth=1.8, zorder=8)
    ax.annotate('Gateway (casa)', (px0, py0), xytext=(px0-210, py0-38), fontsize=9, fontweight='bold', color='white', va='center', zorder=9,
                bbox=dict(fc='#b00020', ec='none', pad=2, alpha=.92))
    ax.set_xlim(745, 1520); ax.set_ylim(1018, 215); ax.axis('off')
    ax.legend(loc='lower right', fontsize=8, framealpha=.92)
    cb = fig.colorbar(plt.cm.ScalarMappable(norm=norm, cmap=cmap), ax=ax, fraction=.035, pad=.005, shrink=.6)
    cb.set_label('SNR del pacchetto (dB)', fontsize=9)

    # grafico SNR/distanza
    ax2 = fig.add_axes([0.52, 0.47, 0.46, 0.42])
    t_far = A['t_far']
    go = [g for g in d_ if g[0] <= t_far]; gr = [g for g in d_ if g[0] > t_far]
    ax2.scatter([g[1] for g in go], [g[3] for g in go], c='#1f6fb4', s=28, label='andata', zorder=4)
    ax2.scatter([g[1] for g in gr], [g[3] for g in gr], c='#e07b00', s=28, marker='s', label='ritorno', zorder=4)
    ax2.axhline(r['snrlim'], color='#b00020', ls='--', lw=1.4, zorder=3)
    ax2.text(5, r['snrlim']+0.5, f"limite di demodulazione {name}: circa {r['snrlim']:g} dB (datasheet SX1276)", color='#b00020', fontsize=8.5, va='bottom')
    for st, (la, lo) in STOPS.items():
        d = dist(HOME, (la, lo)); ax2.axvline(d, color='#1f4e9c', alpha=.35, lw=1)
        ax2.text(d, 15.2, st, rotation=90, fontsize=8, va='top', ha='right', color='#1f4e9c')
    ax2.set_xlim(0, 1500); ax2.set_ylim(-26, 16)
    ax2.set_xlabel('distanza dal gateway in linea d\'aria (m)'); ax2.set_ylabel('SNR (dB)')
    ax2.grid(alpha=.3); ax2.legend(loc='upper right', fontsize=8.5, bbox_to_anchor=(1, .9))
    ax2.set_title('SNR dei pacchetti con dati in funzione della distanza', fontsize=10.5, loc='left')

    # tabella per fascia
    bands = [(0, 500), (500, 800), (800, 2000)]
    rows = []
    for lo_, hi_ in bands:
        ex = [s for s in A['slots'] if lo_ <= s[1] < hi_]
        got = [s for s in ex if s[2]]
        dsel = [g for g in d_ if lo_ <= g[1] < hi_]
        pct = f"{100*len(got)/len(ex):.0f} %" if ex else '-'
        snr_min = f"{min(g[3] for g in dsel)}" if dsel else '-'
        rows.append([f"{lo_}-{hi_ if hi_ < 2000 else 'oltre'} m", f"{len(got)} / {len(ex)}", pct, snr_min])
    tot_ex = len(A['slots']); tot_got = sum(1 for s in A['slots'] if s[2])
    rows.append(['tutto il percorso', f"{tot_got} / {tot_ex}", f"{100*tot_got/tot_ex:.0f} %", f"{min(g[3] for g in d_)}"])
    ax3 = fig.add_axes([0.52, 0.05, 0.46, 0.28]); ax3.axis('off')
    tb = ax3.table(cellText=rows, colLabels=['fascia di distanza', 'ricevuti / attesi', 'consegna', 'SNR minimo (dB)'],
                   loc='upper center', cellLoc='center')
    tb.auto_set_font_size(False); tb.set_fontsize(9.5); tb.scale(1, 1.55)
    for (i, j), c in tb.get_celld().items():
        if i == 0: c.set_facecolor('#dfe6ee'); c.set_text_props(fontweight='bold')
        if i == len(rows): c.set_text_props(fontweight='bold')
    dmax = max(g[1] for g in d_)
    ax3.text(0.0, -0.02, f"Distanza massima con dati: {dmax:.0f} m.  Percorso massimo raggiunto: {A['dmax_track']:.0f} m.  "
             f"Pacchetti attesi: uno ogni 20 s.", fontsize=8.8, transform=ax3.transAxes, va='top')
    fig.suptitle(f"Prova {name} del {r['date']} 2026: percorso, SNR e pacchetti persi", fontsize=13, fontweight='bold', x=0.01, ha='left', y=0.975)
    fig.text(0.01, 0.012, 'Base: Google Maps (© 2026 Google, Airbus, CNES/Airbus, Maxar); traccia: GPS Logger; log: gateway. 868.0 MHz, BW 125 kHz, CR 4/5, 14 dBm.', fontsize=7)
    out = f"mappa_{name}_v2.png"
    fig.savefig(out, dpi=140); plt.close(fig)
    print(name, 'dmax_dati', round(dmax), 'dmax_track', round(A['dmax_track']), rows)
    return A

if __name__ == '__main__':
    for n in (sys.argv[1:] or ['SF7', 'SF9', 'SF12']): make(n)
