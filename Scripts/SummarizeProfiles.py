"""Reduce DreamSFXAgent profile batch reports. Ignore one warm-up pair per sound."""
from collections import defaultdict
from pathlib import Path
import json, statistics, sys


def summarize(paths):
    rows = defaultdict(list)
    inputs = {}
    for filename in paths:
        report = json.loads(Path(filename).read_text(encoding="utf-8-sig"))
        if not report.get("ok"):
            raise ValueError(f"Check failed requests in {filename} before comparing timings")
        for result in report["results"]:
            data = result["data"]
            if "wavePlayer" not in data:
                continue
            name = data["id"]
            signature = (data["sourceRevision"], data["library"], data["wavePath"],
                         json.dumps(data["request"], sort_keys=True))
            if inputs.setdefault(name, signature) != signature:
                raise ValueError(f"Do not pool measurements with different source, wave or controls for {name}")
            direct = data["render"]
            player = data["wavePlayer"]
            if not (direct["metaComparison"]["bitIdentical"] and player["pcm16Equivalent"]
                    and player["signalDelta"]["framesOutsidePcm16Tolerance"] == 0):
                raise ValueError(f"{name} has unequal signals. Inspect signalDelta before profiling.")
            a = direct["performance"]["metasound"]
            b = player["performance"]
            if (a["blockFrames"] != b["blockFrames"] or a["steadyBlocks"] != b["steadyBlocks"]
                    or "proceduralOverWave" not in player):
                raise ValueError(f"{name} requires aligned blocks and at least five full steady blocks")
            # Totals below exclude the last partial block if one exists.
            rows[name].append(dict(
                seconds=direct["durationSeconds"], pcmBytes=data["projectedPcmBytes"],
                measuredFrames=(a["steadyBlocks"]+1)*a["blockFrames"],
                maxAbsDelta=player["signalDelta"]["maxAbsDelta"], setupGraphMs=a["setupMs"],
                setupPlayerMs=b["setupMs"], prepareWaveMs=player["prepareMs"],
                firstGraphUs=a["firstBlockUs"], firstPlayerUs=b["firstBlockUs"],
                graphUs=a["meanUs"], playerUs=b["meanUs"], steadyRatio=player["proceduralOverWave"],
                p95GraphUs=a["p95Us"], p95PlayerUs=b["p95Us"],
                summedGraphMs=(a["firstBlockUs"]+a["meanUs"]*a["steadyBlocks"])/1000,
                summedPlayerMs=(b["firstBlockUs"]+b["meanUs"]*b["steadyBlocks"])/1000))
    if not rows:
        raise ValueError("Supply a batch with profile actions that include a Wave Player comparison")
    summary = {}
    for name, group in rows.items():
        trials = group[1:]
        if len(trials) < 3:
            raise ValueError(f"{name} needs a warm-up and at least three trials")
        med = {key:statistics.median(row[key] for row in trials) for key in group[0]}
        summary[name] = dict(measured=len(trials), warmup=group[0], median=med, trials=trials)
        print(name, len(trials), {k:round(v,5) for k,v in med.items()})
    return summary


if __name__=="__main__":
    if len(sys.argv)<3:
        raise SystemExit("python SummarizeProfiles.py output.json request-report.json [request-report.json ...]")
    out = Path(sys.argv[1])
    out.write_text(json.dumps(summarize(sys.argv[2:]),indent=2)+"\n",encoding="utf-8")
