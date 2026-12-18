#!/usr/bin/env python3
"""
Dataset PMData -> Edge Impulse (series temporelles BPM, 1 Hz, 60 s).

Classes (labels INDEPENDANTS du BPM) :
  activite_legere    = seances "Walk"                (exercise.json)
  activite_soutenue  = seances "Run" et "Treadmill"  (exercise.json)
  repos              = moments eveilles (8h-22h), 0 pas pendant les 10 min
                       precedentes (steps.json), loin de toute seance
Les 5 premieres minutes de chaque seance sont ignorees (le BPM monte avec retard).

Utilisation :
  python make_dataset_final.py --pmdata pmdata --out dataset_final \
      --train p02 p03 p05 --test p04
"""
import argparse, json, os, random, glob
from datetime import datetime
import numpy as np

FMT = "%Y-%m-%d %H:%M:%S"
LEGERE = {"Walk"}
SOUTENUE = {"Run", "Treadmill"}
WIN = 60            # secondes par fichier
SKIP_START = 300    # on ignore les 5 premieres minutes d'une seance
MAX_GAP = 15        # trou maximal toleré entre deux mesures (s)


def ts(s):
    return datetime.strptime(s, FMT).timestamp()


def charger_json(path):
    with open(path, "r", encoding="utf-8") as f:
        txt = f.read()
    try:
        return json.loads(txt)
    except json.JSONDecodeError:  # fichier coupé : on garde le debut valide
        i = txt.rfind("}, {")
        return json.loads(txt[:i + 1] + "]")


def trouver(dossier, nom):
    """steps.json peut s'appeler 'steps (1).json' etc."""
    exact = os.path.join(dossier, nom + ".json")
    if os.path.exists(exact):
        return exact
    c = sorted(glob.glob(os.path.join(dossier, nom + "*.json")))
    if not c:
        raise FileNotFoundError(f"{nom}.json introuvable dans {dossier}")
    return c[0]


def charger_participant(dossier):
    hr = charger_json(trouver(dossier, "heart_rate"))
    t, b = [], []
    for r in hr:
        v = r["value"]
        if v.get("confidence", 0) >= 2 and 30 <= v["bpm"] <= 220:
            t.append(ts(r["dateTime"]))
            b.append(v["bpm"])
    t = np.array(t); b = np.array(b, dtype=float)
    o = np.argsort(t); t, b = t[o], b[o]

    ex = charger_json(trouver(dossier, "exercise"))
    seances = []
    for e in ex:
        d0 = ts(e["startTime"])
        seances.append((e["activityName"], d0, d0 + e["duration"] / 1000.0))

    steps = {}
    for r in charger_json(trouver(dossier, "steps")):
        steps[int(ts(r["dateTime"]) // 60)] = int(r["value"])
    return t, b, seances, steps


def fenetre(t, b, t0):
    """60 valeurs de BPM (1 Hz) a partir de t0, ou None si trop de trous."""
    i = np.searchsorted(t, t0)
    j = np.searchsorted(t, t0 + WIN, side="right")
    if i == 0 or j >= len(t):
        return None
    seg = t[i - 1:j + 1]
    if np.diff(seg).max() > MAX_GAP:
        return None
    if t[i - 1] < t0 - MAX_GAP or t[j] > t0 + WIN + MAX_GAP:
        return None
    grille = t0 + np.arange(WIN)
    return np.interp(grille, t[i - 1:j + 1], b[i - 1:j + 1])


def fenetres_seance(t, b, debut, fin):
    out = []
    x = debut + SKIP_START
    while x + WIN <= fin:
        w = fenetre(t, b, x)
        if w is not None:
            out.append((x, w))
        x += WIN
    return out


def fenetres_repos(t, b, seances, steps):
    interdit = [(d - 1800, f + 3600) for _, d, f in seances]
    interdit.sort()
    out = []
    x = (t[0] // 300 + 1) * 300
    while x + WIN <= t[-1]:
        h = datetime.fromtimestamp(x).hour
        if 8 <= h < 22:
            ok = not any(a <= x + WIN and x <= z for a, z in interdit)
            if ok:
                m0 = int(x // 60)
                if sum(steps.get(m, 0) for m in range(m0 - 10, m0 + 2)) == 0:
                    w = fenetre(t, b, x)
                    if w is not None:
                        out.append((x, w))
        x += 300
    return out


def construire(dossier, cap, cap_repos, rng):
    t, b, seances, steps = charger_participant(dossier)
    res = {"repos": [], "activite_legere": [], "activite_soutenue": []}
    for nom, d, f in seances:
        if nom in LEGERE:
            res["activite_legere"] += fenetres_seance(t, b, d, f)
        elif nom in SOUTENUE:
            res["activite_soutenue"] += fenetres_seance(t, b, d, f)
    res["repos"] = fenetres_repos(t, b, seances, steps)
    for c in res:
        lim = cap_repos if c == "repos" else cap
        rng.shuffle(res[c])
        res[c] = res[c][:lim]
    return res


def ecrire(chemin, w):
    with open(chemin, "w") as f:
        f.write("timestamp,bpm\n")
        for k, v in enumerate(w):
            f.write(f"{k * 1000},{v:.1f}\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pmdata", default="pmdata")
    ap.add_argument("--out", default="dataset_final")
    ap.add_argument("--train", nargs="+", default=["p02", "p03", "p05"])
    ap.add_argument("--test", nargs="+", default=["p04"])
    ap.add_argument("--cap", type=int, default=300, help="max fenetres par classe d'activite et par participant")
    ap.add_argument("--cap-repos", type=int, default=200, help="max fenetres repos par participant")
    ap.add_argument("--cap-test", type=int, default=150, help="max fenetres activite par participant de test (pour viser ~80/20)")
    ap.add_argument("--cap-repos-test", type=int, default=100, help="max fenetres repos par participant de test")
    a = ap.parse_args()
    rng = random.Random(42)

    for split, liste in (("training", a.train), ("testing", a.test)):
        os.makedirs(os.path.join(a.out, split), exist_ok=True)
        total = {}
        for p in liste:
            c1, c2 = (a.cap, a.cap_repos) if split == "training" else (a.cap_test, a.cap_repos_test)
            res = construire(os.path.join(a.pmdata, p), c1, c2, rng)
            for c, ws in res.items():
                for n, (x, w) in enumerate(ws, 1):
                    ecrire(os.path.join(a.out, split, f"{c}.{p}.{n:03d}.csv"), w)
                med = float(np.median([w.mean() for _, w in ws])) if ws else float("nan")
                print(f"{split:8s} {p} {c:18s} {len(ws):4d} fenetres  BPM median {med:5.1f}")
                total[c] = total.get(c, 0) + len(ws)
        print(f"--> {split} total :", total, "\n")


if __name__ == "__main__":
    main()