E=./build/e3d_study.exe
for ra in 0 1; do for c in "$@"; do $E m1 $ra $c 20 > out/m1_${c}_ra$ra.txt & done; done; wait
