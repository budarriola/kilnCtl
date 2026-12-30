#!/bin/bash
# usage: lb_sub.sh <exe> <gains> <set: nosensor|fault> <variant name:env...> ...   (resumes; subsets: nosensor = ok2,ok3,large x cones x power 1.0,0.8 x slip 0,8,12; fault = ok2,ok3,large cone 6, 8 real faults x 600 C / hold x sensors on/off)
E=$1; G=$2; S=$3; shift 3
for v in "$@"; do
  name=${v%%:*}; envs=${v#*:}; args=""; for kv in $envs; do args="$args --env $kv"; done
  if [ $S = nosensor ]; then python lb_run.py $E $G rows/nosensor_$name.csv --set nosensor --plants ok2,ok3,large --pwrs 1.0,0.8 --slips 0,8,12 $args --workers 4 > /dev/null
  else python lb_run.py $E $G rows/fault_$name.csv --set fault --plants ok2,ok3,large --cones 6 $args --workers 4 > /dev/null; fi
done
echo done > rows/${S}_done.txt
