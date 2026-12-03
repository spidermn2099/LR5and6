"""Builds the two graphs for the report from data/experiment.csv.

Usage: python scripts/plot_results.py [experiment.csv] [output_dir]
"""
import csv
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

csv_path = Path(sys.argv[1] if len(sys.argv) > 1 else "data/experiment.csv")
out_dir = Path(sys.argv[2] if len(sys.argv) > 2 else "diagrams")
out_dir.mkdir(parents=True, exist_ok=True)

rows = defaultdict(list)
with csv_path.open(newline="", encoding="utf-8") as file:
    for row in csv.DictReader(file):
        rows[int(row["count"])].append(row)

counts = sorted(rows)
export_runs = {c: [float(r["export_ms"]) for r in rows[c]] for c in counts}
import_runs = {c: [float(r["import_ms"]) for r in rows[c]] for c in counts}
mean = lambda values: sum(values) / len(values)


def comma(value, digits=3):
    return f"{value:.{digits}f}".replace(".", ",")


print("Таблица времени, мс (запуск 1, 2, 3, среднее):")
for title, runs in (("экспорт", export_runs), ("импорт", import_runs)):
    print(title)
    for c in counts:
        cells = " | ".join(comma(v) for v in runs[c])
        print(f"  {c} | {cells} | {comma(mean(runs[c]))}")

print("Таблица проверки:")
for c in counts:
    first = rows[c][0]
    print(f"  {c} | ключей {first['keys']} | значений {first['values']} | "
          f"JSON {first['json_bytes']} байт | "
          f"расхождений {first['structure_diff']}/{first['type_diff']}/{first['data_diff']}")

plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 11})

fig, ax = plt.subplots(figsize=(7.2, 4.5))
for runs, label, color in ((export_runs, "Экспорт (реестр → JSON)", "#1f6fb2"),
                           (import_runs, "Импорт (JSON → реестр)", "#d9731a")):
    for c in counts:
        ax.scatter([c] * len(runs[c]), runs[c], color=color, alpha=0.35, s=22)
    ax.plot(counts, [mean(runs[c]) for c in counts], marker="o", color=color,
            label=label + ", среднее")
ax.set_xticks(counts)
ax.set_xlabel("Количество значений в ветке")
ax.set_ylabel("Время, мс")
ax.set_title("Время экспорта и импорта (точки — отдельные запуски)")
ax.grid(True, alpha=0.3)
ax.legend()
fig.tight_layout()
fig.savefig(out_dir / "graph_time.png", dpi=200)

fig, ax = plt.subplots(figsize=(7.2, 4.5))
sizes = [int(rows[c][0]["json_bytes"]) / 1024 for c in counts]
ax.plot(counts, sizes, marker="s", color="#2e8b57")
for c, size in zip(counts, sizes):
    ax.annotate(comma(size, 1) + " КБ", (c, size), textcoords="offset points",
                xytext=(0, 8), ha="center")
ax.set_xticks(counts)
ax.set_xlabel("Количество значений в ветке")
ax.set_ylabel("Размер JSON-файла, КБ")
ax.set_title("Размер файла экспорта")
ax.grid(True, alpha=0.3)
fig.tight_layout()
fig.savefig(out_dir / "graph_size.png", dpi=200)
print("Графики сохранены в", out_dir)
