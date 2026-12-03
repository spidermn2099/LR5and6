"""Draws the two diagrams of the report: structure scheme and sequence diagram.

Usage: python diagrams/make_diagrams.py [output_dir]
"""
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch

out_dir = Path(sys.argv[1] if len(sys.argv) > 1 else "diagrams")
out_dir.mkdir(parents=True, exist_ok=True)
plt.rcParams.update({"font.family": "DejaVu Sans"})

BOX = dict(boxstyle="round,pad=0.02,rounding_size=0.25", linewidth=1.3)


def box(ax, x, y, w, h, text, face, size=9.5):
    ax.add_patch(FancyBboxPatch((x - w / 2, y - h / 2), w, h, facecolor=face,
                                edgecolor="#2b3a4a", **BOX))
    ax.text(x, y, text, ha="center", va="center", fontsize=size)


def arrow(ax, x1, y1, x2, y2, style="-|>"):
    ax.annotate("", xy=(x2, y2), xytext=(x1, y1),
                arrowprops=dict(arrowstyle=style, color="#2b3a4a", lw=1.3,
                                shrinkA=0, shrinkB=0))


# ---------------------------------------------------------------- scheme
fig, ax = plt.subplots(figsize=(4.4, 7.6))
ax.set_xlim(0, 11)
ax.set_ylim(0, 19.2)
ax.axis("off")
items = [
    ("Интерфейс:\nкомандная строка / меню", "#e8eef5"),
    ("Генератор тестовых данных\n(20, 100, 300 значений)", "#e8eef5"),
    ("Ветка Source\nHKCU\\Software\\LabRegExport\\Source", "#fdf1d6"),
    ("Экспорт: RegQueryInfoKey,\nRegEnumKeyEx, RegEnumValue", "#dff0e2"),
    ("JSON-файл\nresults/export_N.json", "#fdf1d6"),
    ("Импорт: разбор JSON, RegDeleteTree,\nRegCreateKeyEx, RegSetValueEx", "#dff0e2"),
    ("Ветка Target\nHKCU\\Software\\LabRegExport\\Target", "#fdf1d6"),
    ("Сравнение: структура,\nтипы, содержимое", "#f5dede"),
    ("Результаты:\nexperiment.csv, control.csv", "#e8eef5"),
]
ys = [18.2 - i * 2.1 for i in range(len(items))]
for (text, color), y in zip(items, ys):
    box(ax, 4.6, y, 8.6, 1.45, text, color, 8.6)
for upper, lower in zip(ys[:-1], ys[1:]):
    arrow(ax, 4.6, upper - 0.73, 4.6, lower + 0.73)
# state before export goes straight to the comparison
x_side = 9.6
ax.plot([8.9, x_side], [ys[2], ys[2]], color="#2b3a4a", lw=1.3)
ax.plot([x_side, x_side], [ys[2], ys[7]], color="#2b3a4a", lw=1.3)
arrow(ax, x_side, ys[7], 8.9, ys[7])
ax.text(x_side + 0.15, (ys[2] + ys[7]) / 2, "состояние до\nэкспорта", rotation=90,
        ha="left", va="center", fontsize=8)
fig.savefig(out_dir / "architecture.png", dpi=200, bbox_inches="tight")
plt.close(fig)

# -------------------------------------------------------------- sequence
fig, ax = plt.subplots(figsize=(7.4, 5.4))
ax.set_xlim(0, 14)
ax.set_ylim(0, 11.6)
ax.axis("off")
lanes = {"Программа": 1.6, "Ветка Source": 5.2, "Файл JSON": 8.8, "Ветка Target": 12.4}
for name, x in lanes.items():
    box(ax, x, 11.0, 2.9, 0.9, name, "#e8eef5", 9.5)
    ax.plot([x, x], [10.5, 0.2], color="#7b8794", lw=1, ls="--")
steps = [
    ("Программа", "Ветка Source", "RegCreateKeyEx / RegSetValueEx\n(создание N значений)"),
    ("Ветка Source", "Программа", "RegEnumKeyEx / RegEnumValue\n(снимок «до экспорта»)"),
    ("Ветка Source", "Программа", "RegEnumKeyEx / RegEnumValue\n(чтение для экспорта)"),
    ("Программа", "Файл JSON", "запись JSON-файла"),
    ("Файл JSON", "Программа", "чтение и разбор JSON"),
    ("Программа", "Ветка Target", "RegDeleteTree, RegCreateKeyEx,\nRegSetValueEx"),
    ("Ветка Target", "Программа", "RegEnumKeyEx / RegEnumValue\n(снимок «после импорта»)"),
]
y = 9.6
for number, (src, dst, label) in enumerate(steps, 1):
    x1, x2 = lanes[src], lanes[dst]
    arrow(ax, x1, y, x2, y)
    ax.text((x1 + x2) / 2, y + 0.12, f"{number}. {label}", ha="center",
            va="bottom", fontsize=8,
            bbox=dict(facecolor="white", edgecolor="none", pad=1.5))
    y -= 1.25
ax.plot([1.6, 3.6, 3.6, 1.6], [y + 0.2, y + 0.2, y - 0.5, y - 0.5], color="#2b3a4a", lw=1.3)
arrow(ax, 3.6, y - 0.5, 1.6, y - 0.5)
ax.text(3.8, y - 0.15, "8. сравнение «до» и «после»,\n    запись строки в CSV", ha="left",
        va="center", fontsize=8)
fig.savefig(out_dir / "sequence.png", dpi=200, bbox_inches="tight")
print("Диаграммы сохранены в", out_dir)
