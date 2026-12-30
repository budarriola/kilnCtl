#!/bin/bash
# usage: lb_width.sh <exe> <gains> "<mode:extra env...>" ... ; runs the width set (6 plants x cones 04,6,10 x power 100/90/80 x slip 0,5,8,10,12) per variant
E=$1; G=$2; shift 2
for v in "$@"; do
  name=${v%%:*}; envs=${v#*:}
  args=""; for kv in $envs; do args="$args --env $kv"; done
  for c in 04 6 10; do
    
    python lb_run.py $E $G rows/width_${name}_c$c.csv --set width --cones $c $args --workers 4 > /dev/null
  done
done
echo ALLDONE > rows/width_done.txt
