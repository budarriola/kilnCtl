#define main main_unused
#include "g3fix_drv.c"
#undef main
/* weld in the off zone (steady rise r), neighbours drive duty 0.6 until td then 0.05 (just cut). trip time after td, per build */
int main(void){
  float rs[]={1.1f,1.5f,2.0f,3.0f}; float ns[]={0.3f,2.0f};
  for(int a=0;a<2;a++)for(int b=0;b<4;b++){ double sum=0,mx=0; int n=0,lost=0; double mxC=0;
    for(int td=300;td<900;td+=7)for(int s=1;s<=3;s++){ rng=s*2654435761u+td; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(20); thermal_guard_input_t in=I(); in.full_power_rate_c_per_min=8; double x=300; int at=-1;
      for(int t=0;t<3600&&at<0;t++){ x+=rs[b]/60; in.other_zones_duty=t<td?0.6f:0.05f; in.measurement_c=(float)x+ns[a]*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; }
      n++; if(at<0){lost++;continue;} double d=at-td; sum+=d; if(d>mx){mx=d;} if(x-300>mxC) mxC=x-300; }
    printf("neighcut weld %.1f C/min noise %.1f: trips %d/%d mean s after cut %.0f max %.0f rise at trip max %.1f\n",rs[b],ns[a],n-lost,n,n-lost?sum/(n-lost):0.0,mx,mxC); }
  return 0; }
