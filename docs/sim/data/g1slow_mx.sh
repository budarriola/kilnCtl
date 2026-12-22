#!/bin/bash
# usage: mx.sh matrix.csv -> "g1runs bad"
awk -F, 'NR>1{ g1 += ($12 ~ / g1 /); bad=0; if ($3=="fault") bad=1; for(i=8;i<=10;i++){ v=$i; if (v+0>0.35||v+0<-0.35) bad=1 } b+=bad; if (bad) list=list" "$1 } END{printf "g1runs %d bad %d\n", g1, b}' "$1"
