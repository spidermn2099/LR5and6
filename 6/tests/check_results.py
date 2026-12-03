"""Checks the CSV files produced by `RegExport.exe experiments`.

Usage: python tests/check_results.py [experiment.csv] [control.csv]
Exit code 0 means that every check passed.
"""
import csv
import sys
from pathlib import Path

experiment = Path(sys.argv[1] if len(sys.argv) > 1 else "data/experiment.csv")
control = Path(sys.argv[2] if len(sys.argv) > 2 else "data/control.csv")
errors = []


def expected_keys(count):
    # root + sections of 20 values + leaf keys of 5 values
    return 1 + -(-count // 20) + -(-count // 5)


with experiment.open(newline="", encoding="utf-8") as file:
    rows = list(csv.DictReader(file))
if len(rows) != 9:
    errors.append(f"experiment.csv: expected 9 rows, found {len(rows)}")
for row in rows:
    where = f"count={row['count']} run={row['run']}"
    count = int(row["count"])
    if count not in (20, 100, 300):
        errors.append(f"{where}: unexpected series size")
    if int(row["values"]) != count:
        errors.append(f"{where}: exported {row['values']} values")
    if int(row["keys"]) != expected_keys(count):
        errors.append(f"{where}: unexpected number of keys {row['keys']}")
    for column in ("structure_diff", "type_diff", "data_diff"):
        if int(row[column]) != 0:
            errors.append(f"{where}: {column} = {row[column]}")
    if row["valid"] != "1":
        errors.append(f"{where}: valid = {row['valid']}")
    if float(row["export_ms"]) <= 0 or float(row["import_ms"]) <= 0:
        errors.append(f"{where}: non-positive time")

with control.open(newline="", encoding="utf-8") as file:
    cases = list(csv.DictReader(file))
if len(cases) != 6:
    errors.append(f"control.csv: expected 6 rows, found {len(cases)}")
for case in cases:
    for name in ("structure", "types", "data"):
        if case[f"expected_{name}"] != case[{"structure": "structure_diff",
                                           "types": "type_diff",
                                           "data": "data_diff"}[name]]:
            errors.append(f"control '{case['case']}': {name} differs from expected")
    if case["valid"] != "1":
        errors.append(f"control '{case['case']}': valid = {case['valid']}")

if errors:
    print("FAILED:")
    for error in errors:
        print(" -", error)
    sys.exit(1)
print("OK: 9 experiment rows and 6 control rows are consistent")
