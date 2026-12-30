#define main main_unused
#include "g3fix_drv.c"
#undef main
/* coupled weld: neighbours driven (duty 0.8) all the time, full-power rate 8 C/min, zone welded at rate r (C/min) with noise; trip time per build */
int main(void){
  float rs[]={4.2f,4.5f,5.0f,6.0f}; float ns[]={0.3f,2.0f};
  for(int a=0;a<2;a++)for(int b=0;b<4;b++){ double sum=0; int n=0,tr=0,mx=0;
    for(int s=1;s<=300;s++){ rng=s*2654435761u; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(1000); thermal_guard_input_t in=I(); in.full_power_rate_c_per_min=8; in.other_zones_duty=0.8f; double x=300; int at=-1;
      for(int t=0;t<3600&&at<0;t++){ x+=rs[b]/60; in.measurement_c=(float)x+ns[a]*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; }
      n++; if(at>=0){tr++;sum+=at;if(at>mx)mx=at;} }
    printf("coupled weld %.1f C/min noise %.1f (margin off): trips %d/%d mean %.0f max %d\n",rs[b],ns[a],tr,n,tr?sum/tr:0.0,mx); }
  return 0; }
