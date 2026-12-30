E=./build/e3d_study.exe
for ra in 0 1; do for m in 1 2; do for c in "$@"; do $E dead $ra $c 5 $m > out/dead_${c}_ra${ra}_m$m.txt & done; done; done; wait
