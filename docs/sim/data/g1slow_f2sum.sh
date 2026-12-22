#!/bin/bash
# usage: f2sum.sh label1=file1 label2=file2 ... ; prints one line per fault row
files=("$@")
first=${files[0]#*=}
n=$(wc -l < $first)
for i in $(seq 2 $n); do
  key=$(sed -n "${i}p" $first | awk -F, '{printf "%s z%s p%s %s %s", $1,$2,$3,$4,$5}')
  line="$key"
  for lf in "${files[@]}"; do
    f=${lf#*=}
    cell=$(sed -n "${i}p" $f | awk -F, '{e=($7=="done")?"ok":"F"; printf "%s %s g%s ov%s pk%s", e, $8, ($9==""?"-":$9), ($10==""?"-":$10), $12}')
    line="$line | ${lf%%=*}: $cell"
  done
  echo "$line"
done
