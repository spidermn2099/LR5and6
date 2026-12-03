# Lab 6, section A, variant 4: export and restore of a training registry branch

RegExport.exe exports a branch of HKCU\Software\LabRegExport to JSON and imports it
into another branch (REG_SZ, REG_DWORD, REG_QWORD, REG_BINARY).

## Build
Open Lab06RegExport.sln in Visual Studio 2022, choose x64 / Release, Build.

## Run
    RegExport                      interactive menu
    RegExport gen Source 20        create a test branch with 20 values
    RegExport export Source results/export.json
    RegExport import results/export.json Target   (Target is cleared first)
    RegExport verify Source Target
    RegExport experiments          20, 100, 300 values x 3 runs + control experiment
    RegExport clean                delete HKCU\Software\LabRegExport

Only HKCU\Software\LabRegExport is ever touched.
`experiments` writes results/experiment.csv, results/control.csv, results/export_N.json.

## After the experiments
    copy results\experiment.csv data\ ; copy results\control.csv data\
    python tests/check_results.py
    python scripts/plot_results.py        (graph_time.png, graph_size.png -> diagrams/)
