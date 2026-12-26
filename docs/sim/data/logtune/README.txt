LOGTUNE data. Scripts use the working folder C:/wt/logtune_scratch (series.csv made by extract.py from the poll log; aaz.dll built from
firmware/KilnFW/App/drivers/control/autotune_allzones_ident.c with MSVC: cl /O2 /LD /I<control dir> autotune_allzones_ident.c /Fe:aaz.dll /link /EXPORT:<each aaz_ function used>).
Firings: a copy of a built sim_realexec.exe (from the CPHOLD build, read only) driven by runfire.py / m2.py with the gains files in gains/.
log_extract_10s.csv: 10 s rows of the three needed stretches (UTC); no address, credentials or personal data.
