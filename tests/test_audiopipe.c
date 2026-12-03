/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
#include <stdio.h>
#include <stdlib.h>
#include "audiopipe.h"
/* Simula: productor a 48000 Hz * (1+ppm) en rafagas de 480 muestras; consumidor 59.94 Hz.
 * Con compensacion suave de deriva, +-0,2% no debe provocar recortes, vaciados ni saltos bruscos. */
int main(void){
    int fails = 0;
    int p[2]; if(pipe(p)) return 1;
    audio_t a; audio_start(&a,p[0]);
    int16_t blk[480*2];
    int16_t chunk[802*2];
    double drifts[] = {0.0, 0.002, -0.002};
    for (int d=0; d<3; d++){
        memset(&a.sent,0,sizeof a.sent); a.underruns=a.dropped=0;
        long seq=0; long prev=-1; long exact_gaps=0; long big_jumps=0; long bad=0; long total_out=0;
        double tprod=0, tcons=0; int frames=0;
        double prodrate=48000.0*(1+drifts[d]);
        for (frames=0; frames<60*60; frames++){            /* 60 s de video */
            tcons = (frames+1)/59.94;
            while (tprod < tcons){                          /* produce rafagas hasta ese instante */
                /* onda triangular continua 0..16000..0 para medir suavidad sin saltos de wrap */
                for(int i=0;i<480;i++){
                    long ph = seq % 32000;
                    int16_t s = (int16_t)(ph < 16000 ? ph : 32000 - ph);
                    blk[i*2] = s; blk[i*2+1] = s;
                    seq++;
                }
                if (write(p[1],blk,sizeof blk)!=sizeof blk) return 2;
                tprod += 480.0/prodrate;
            }
            usleep(200);                                    /* deja trabajar al hilo lector */
            int n=audio_next_count(&a); audio_take(&a,chunk,n); total_out+=n;
            for(int i=0;i<n;i++){
                int v=chunk[i*2]; if(chunk[i*2]!=chunk[i*2+1]) bad++;
                if(v==0 && prev<0) continue;                /* silencio inicial */
                if(prev>=0){
                    long diff = labs((long)v - prev);
                    if(diff != 1) exact_gaps++;
                    if(diff > 3) big_jumps++;
                }
                prev=v;
            }
        }
        if (d == 0 && (a.underruns || a.dropped || exact_gaps || bad)) fails++;      /* sin deriva: bit-exacto */
        if (d == 1 && (a.underruns || a.dropped || big_jumps || bad)) fails++;       /* +0,2%: 0 cortes ni saltos */
        if (d == 2 && (a.underruns || a.dropped || big_jumps || bad)) fails++;       /* -0,2%: 0 vaciados ni saltos */
        if (total_out != 3600L * 8008 / 10) fails++;                                 /* 800,8 muestras por frame */
        printf("deriva %+.1f%%: salida=%ld (esperado %ld) vaciados=%lu recortados=%lu saltos_bruscos=%ld canales_distintos=%ld\n",
            drifts[d]*100,total_out,3600L*8008/10,a.underruns,a.dropped,big_jumps,bad);
        a.primed=0; a.count=0; a.rd=0; a.frac=0.0; a.rate=1.0; a.err_smooth=0.0;
    }
    printf(fails ? "\n%d FALLOS\n" : "\ntodo correcto\n", fails);
    return fails != 0;
}
