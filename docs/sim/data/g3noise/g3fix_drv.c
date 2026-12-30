/* review driver: same scenarios against old / new thermal_guard.c (selected by /I) */
#include "thermal_guard.c"
#include <stdlib.h>
static uint32_t rng;
static float un(void){ rng = rng*1664525u+1013904223u; return ((float)(rng>>8)/16777216.0f)-0.5f; }
static thermal_guard_cfg_t C(float margin){ thermal_guard_cfg_t c; memset(&c,0,sizeof c); c.max_temp_c=1400; c.min_temp_c=-50; c.runaway_margin_c=margin; return c; }
static thermal_guard_input_t I(void){ thermal_guard_input_t in; memset(&in,0,sizeof in); in.sensor_ok=true; in.dt_s=1; in.no_setpoint=true; return in; }
typedef struct { int n, trips; double sum; int mx; int rate; } R;
static void add(R*r,int at,const char*d){ r->n++; if(at>=0){ r->trips++; r->sum+=at; if(at>r->mx) r->mx=at; if(strstr(d,"rate")) r->rate++; } }
static void pr(const char*n,R*r){ printf("%-74s trips %d/%d (rate %d) mean %.0f max %d\n",n,r->trips,r->n,r->rate,r->trips?r->sum/r->trips:0.0,r->mx); }

/* A: coast  rise(t) = A1(1-exp(-t/t1)) + A2(1-exp(-t/t2)) - loss*t */
static void coast(float T0,float A1,float t1,float A2,float t2,float loss,float noise,float margin,int seeds,const char*nm){
  R r; memset(&r,0,sizeof r);
  for(int s=1;s<=seeds;s++){ rng=s*2654435761u+12345u; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(margin); thermal_guard_input_t in=I(); int at=-1;
    for(int t=0;t<3600&&at<0;t++){ in.measurement_c=T0+A1*(1-expf(-t/t1))+A2*(1-expf(-t/t2))-loss/60*t+noise*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; }
    add(&r,at,g.detail);} pr(nm,&r); }
/* B: weld: rate from r0 C/min decaying with tau, optional invalid every p s, held every h */
static void weld(float T0,float r0,float tau,float noise,int inv,float margin,int full,int seeds,const char*nm){
  R r; memset(&r,0,sizeof r);
  for(int s=1;s<=seeds;s++){ rng=s*2654435761u+12345u; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(margin); thermal_guard_input_t in=I(); int at=-1;
    if(full){in.other_zones_duty=0.8f; in.full_power_rate_c_per_min=(float)full/10.0f;}
    for(int t=0;t<7200&&at<0;t++){ in.sensor_ok=!(inv&&t%inv==inv-1); in.measurement_c=T0+r0/60*tau*(1-expf(-t/tau))+noise*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; }
    add(&r,at,g.detail);} pr(nm,&r); }
/* C: neighbours heat this off zone at rate q (C/min) until time td, then neighbours' duty falls below 0.3 at once and the heat inflow decays with tau tc */
static void neigh(float T0,float q,float tc,float noise,int seeds,float margin,const char*nm){
  R r; memset(&r,0,sizeof r);
  for(int td=300;td<900;td+=7) for(int s=1;s<=seeds;s++){ rng=s*2654435761u+12345u+td; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(margin); thermal_guard_input_t in=I(); int at=-1; double x=T0;
    in.full_power_rate_c_per_min=8;
    for(int t=0;t<3600&&at<0;t++){ double rate=t<td?q:q*exp(-(t-td)/tc)-0.2*(1-exp(-(t-td)/tc)); x+=rate/60; in.other_zones_duty=t<td?0.6f:0.1f; in.measurement_c=(float)x+noise*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; }
    add(&r,at,g.detail);} pr(nm,&r); }
/* D: a single step in the reading (source change, slipped couple) of S C at time ts, flat otherwise */
static void step(float S,int seeds,float noise,const char*nm){ R r; memset(&r,0,sizeof r);
  for(int ts=290;ts<900;ts+=5) for(int s=1;s<=seeds;s++){ rng=s*2654435761u+ts; thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(20); thermal_guard_input_t in=I(); int at=-1;
    for(int t=0;t<3600&&at<0;t++){ in.measurement_c=120+(t>=ts?S:0)+noise*un(); if(thermal_guard_tick(&g,&c,&in)) at=t; }
    add(&r,at,g.detail);} pr(nm,&r); }
/* E: hold with heat-off stretches of len s between 10 s pulses; weld rising q C/min */
static void pulses(float T0,int len,float q,const char*nm){ R r; memset(&r,0,sizeof r); thermal_guard_state_t g; thermal_guard_reset(&g); thermal_guard_cfg_t c=C(20); thermal_guard_input_t in=I(); int at=-1; int k=0;
  for(int t=0;t<7200&&at<0;t++){ if(++k>=len+10)k=0; in.commanded_duty=k<10?0.17f:0.0f; in.measurement_c=T0+q/60*t; if(thermal_guard_tick(&g,&c,&in)) at=t; } add(&r,at,g.detail); pr(nm,&r); }
int main(void){
  char b[200];
  puts("== A healthy coast after heat-off, one-zone (no neighbours, no CT)");
  { float taus[]={30,66,120,200,300,437}; float Ts[]={50,300,600,800,950};
    for(int i=0;i<5;i++)for(int j=0;j<6;j++)for(int A=0;A<3;A++)for(int n=0;n<3;n++){ float a=(float[]){8,15,19}[A], z=(float[]){0,0.3f,2}[n];
      sprintf(b,"coast T%.0f A%.0f tau%.0f noise %.1f",Ts[i],a,taus[j],z); coast(Ts[i],a,taus[j],0,1,0.0f,z,20,n?40:1,b);} }
  puts("== A2 two-lag coast (fast + slow), T950 settle 120 and T300 settle 300");
  for(int i=0;i<2;i++)for(int a=0;a<4;a++)for(int f=0;f<3;f++)for(int n=0;n<2;n++){ float T=i?950.0f:300.0f, A1=(float[]){5,10,15,18}[a], t1=(float[]){40,60,90}[f]; sprintf(b,"2lag T%.0f A1 %.0f t1 %.0f A2 4 t2 600 loss0.1 n%.1f",T,A1,t1,n?0.3:0.0); coast(T,A1,t1,4,600,0.1f,n?0.3f:0,1000,n?40:1,b);}
  puts("== B weld");
  { float r0[]={1.05f,1.2f,1.5f,3,8}; float ta[]={1800,3600,20000}; for(int i=0;i<5;i++)for(int j=0;j<3;j++)for(int n=0;n<3;n++){ float z=(float[]){0,0.3f,2}[n]; sprintf(b,"weld 1100C r0 %.2f tau %.0f noise %.1f",r0[i],ta[j],z); weld(1100,r0[i],ta[j],z,0,20,0,n?40:1,b);} }
  puts("== B2 weld, decaying fast (thermal lag behind full-power), margin off");
  { float ta[]={250,280,400,600}; for(int j=0;j<4;j++)for(int n=0;n<3;n++){ float z=(float[]){0,0.3f,2}[n]; sprintf(b,"weld 1100C r0 8 tau %.0f noise %.1f",ta[j],z); weld(1100,8,ta[j],z,0,1000,0,n?40:1,b);} }
  puts("== B3 weld with one invalid tick every P s");
  { int P[]={45,60,90,120,170,181,200,300}; for(int i=0;i<8;i++)for(int q=0;q<2;q++){ sprintf(b,"weld 1100C %.1f C/min invalid every %d s",q?3.0:1.5,P[i]); weld(1100,q?3.0f:1.5f,1e6f,0.3f,P[i],20,0,20,b);} }
  puts("== B4 coupled weld (neighbours at 0.8), threshold half full rate");
  { float fr[]={20,30,40}; for(int i=0;i<3;i++)for(int k=0;k<3;k++)for(int n=0;n<3;n++){ float q=fr[i]/20*(1.05f+0.25f*k), z=(float[]){0,0.3f,2}[n]; sprintf(b,"coupled weld full %.1f rise %.2f noise %.1f",fr[i]/10,q,z); weld(1100,q,1e6f,z,0,1000,(int)fr[i],n?40:1,b);} }
  puts("== C healthy off zone heated by neighbours whose duty then drops below 0.3");
  { float q[]={0.8f,1.1f,1.5f,2,3}; float tc[]={20,60,120,200,300,437}; for(int i=0;i<5;i++)for(int j=0;j<6;j++)for(int h=0;h<2;h++){ sprintf(b,"neigh T%d q %.1f tc %.0f n0.3",h?950:300,q[i],tc[j]); neigh(h?950.0f:300.0f,q[i],tc[j],0.3f,3,1000,b);} }
  puts("== D reading step");
  { float S[]={1.2f,2,2.5f,3.2f,4,6}; for(int i=0;i<6;i++){ sprintf(b,"step %.1f C noise 0.1",S[i]); step(S[i],3,0.1f,b);} }
  puts("== E pulses");
  { int L[]={170,230,250,290,310,410,430,470,490}; for(int i=0;i<9;i++)for(int h=0;h<2;h++){ sprintf(b,"off stretch %d s, T%d, 1.5 C/min",L[i],h?1000:300); pulses(h?1000.0f:300.0f,L[i],1.5f,b);} }
  return 0; }
