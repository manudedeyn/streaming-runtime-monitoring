#include "marker_ok.tab.h"
#include <stdio.h>
#include <string.h>
static volatile int g_snaps;
static int on_prefix(mkopstate*ps, mkopstate*c, MKOSTYPE const*r){ (void)ps;(void)c;(void)r; g_snaps++; return 0; }
static int push(mkopstate*ps,int tok,long long ts,long val,C*ctx){
  MKOSTYPE v; memset(&v,0,sizeof(v)); v.event.ts=ts; v.event.value=val;
  MKOLTYPE loc; memset(&loc,0,sizeof(loc));
  return mkopush_parse(ps,tok,&v,&loc,ctx);
}
int main(void){
  long threshold=200; long m[]={50,300,210,80,1000,200,201}; int K=7, exp=0;
  for(int i=0;i<K;i++) if(m[i]>threshold) exp++;
  mkopstate*ps=mkopstate_new(); mkopstate_set_prefix_callback(ps,on_prefix);
  C ctx; memset(&ctx,0,sizeof(ctx)); ctx.suppress_output=1;
  g_snaps=0; int premature=0; long long ts=1000;
  push(ps,TIER,ts++,threshold,&ctx); if(g_snaps)premature=1;
  for(int i=0;i<K;i++){ push(ps,MEASURE,ts++,m[i],&ctx); if(g_snaps)premature=1; }
  push(ps,SESSION_END,ts++,0,&ctx);
  printf("  marker-based inherited threshold: %ld\n", threshold);
  printf("  snapshots: %d (exp 1)  premature: %s\n", g_snaps, premature?"YES(BUG)":"no");
  printf("  captured threshold: %ld (exp %ld)\n", ctx.latest.threshold, threshold);
  printf("  captured checks: %d (exp %d)   breaches: %d (exp %d)\n", ctx.latest.checks,K,ctx.latest.breaches,exp);
  int ok=(g_snaps==1)&&!premature&&ctx.latest.threshold==threshold&&ctx.latest.checks==K&&ctx.latest.breaches==exp;
  printf("\n  RESULT: %s\n", ok?"PASS - marker-based (general) inheritance works through the clone":"FAIL");
  mkopstate_delete(ps); return ok?0:1;
}
