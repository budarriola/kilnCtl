/* follow-up: low-noise coast aggregate with measured-response settle, and neighbour duty RAMPED down */
#define main main_unused
#include "g3fix_drv.c"
#undef main
static int one(float T0,float A,float tau,float loss,float noise,float resp,uint32_t seed){ rng=seed; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(20); thermal_guard_input_t in=I(); in.response_time_s=resp;
  for(int t=0;t<2400;t++){ in.measurement_c=T0+A*(1-expf(-t/tau))-loss/60*t+noise*un(); if(thermal_guard_tick(&g,&c,&in)) return t; } return -1; }
int main(void){
  float noises[]={0,0.1f,0.3f,0.5f,1.0f}; float Ts[]={120,600,750,950};
  for(int i=0;i<4;i++)for(int r=0;r<2;r++)for(int n=0;n<5;n++){ int tr=0,N=0; for(float A=4;A<=19;A+=1)for(float tau=30;tau<=440;tau+=10)for(int s=1;s<=6;s++){ N++; tr+=one(Ts[i],A,tau,0.1f,noises[n],r?180.0f:0.0f,s*2654435761u+(uint32_t)(A*977+tau*31))>=0; }
    printf("coast grid T%.0f resp %s noise %.1f: guard 3 faults %d/%d\n",Ts[i],r?"180":"unknown",noises[n],tr,N); }
  /* neighbour duty falls linearly from 0.6 to 0.05 over D s; heat into the off zone follows the duty with lag tc */
  float D[]={1,120,300,600}; float q[]={1.1f,1.5f,2.0f}; float tcs[]={30,60,120};
  for(int h=0;h<2;h++)for(int d=0;d<4;d++)for(int k=0;k<3;k++)for(int j=0;j<3;j++){ int tr=0,N=0; for(int td=300;td<900;td+=7)for(int s=1;s<=3;s++){ rng=s*2654435761u+td; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(1000); thermal_guard_input_t in=I(); in.full_power_rate_c_per_min=8; double x=h?950:300,f=q[k]; int at=-1;
        for(int t=0;t<3600&&at<0;t++){ double du=t<td?0.6:(t<td+D[d]?0.6-0.55*(t-td)/D[d]:0.05); double want=(q[k]+0.3)*du/0.6-0.3; f+=(want-f)/tcs[j]; x+=f/60; in.other_zones_duty=(float)du; in.measurement_c=(float)x+0.3f*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; } N++; tr+=at>=0; }
     printf("neigh ramp-down T%d over %.0f s, neighbour heating %.1f C/min, lag %.0f s: %d/%d\n",h?950:300,D[d],q[k],tcs[j],tr,N); }
  return 0; }
