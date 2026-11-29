/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
#include <stdio.h>
#include <stdlib.h>
#include "../audiopipe.h"
/* Simula: productor a 48000 Hz * (1+ppm) en rafagas de 480 muestras; consumidor 59.94 Hz. */
int main(void){
    int fails = 0;
    int p[2]; if(pipe(p)) return 1;
    audio_t a; audio_start(&a,p[0]);
    int16_t blk[480*2];
    int16_t chunk[802*2];
    double drifts[] = {0.0, 0.002, -0.002};
    for (int d=0; d<3; d++){
        memset(&a.sent,0,sizeof a.sent); a.underruns=a.dropped=0;
        long seq=0; long expect=-1; long gaps=0; long bad=0; long total_out=0;
        double tprod=0, tcons=0; int frames=0;
        double prodrate=48000.0*(1+drifts[d]);
        for (frames=0; frames<60*60; frames++){            /* 60 s de video */
            tcons = (frames+1)/59.94;
            while (tprod < tcons){                          /* produce rafagas hasta ese instante */
                for(int i=0;i<480;i++){ blk[i*2]=(int16_t)(seq&0x7fff); blk[i*2+1]=(int16_t)(seq&0x7fff); seq++; }
                if (write(p[1],blk,sizeof blk)!=sizeof blk) return 2;
                tprod += 480.0/prodrate;
            }
            usleep(200);                                    /* deja trabajar al hilo lector */
            int n=audio_next_count(&a); audio_take(&a,chunk,n); total_out+=n;
            for(int i=0;i<n;i++){
                int v=chunk[i*2]; if(chunk[i*2]!=chunk[i*2+1]) bad++;
                if(v==0 && expect<0) continue;              /* silencio inicial */
                if(expect>=0 && v!=(int)(expect&0x7fff)) gaps++;
                expect=(long)v+1;
            }
        }
        if (d == 0 && (a.underruns || a.dropped || gaps || bad)) fails++;            /* sin deriva: perfecto */
        if (d == 1 && (a.dropped == 0 || a.underruns || gaps > 10 || bad)) fails++;  /* PC mas rapido: recorta, pocos cortes */
        if (d == 2 && (a.underruns > 10 || bad)) fails++;                            /* PC mas lento: pocos huecos */
        if (total_out != 3600L * 8008 / 10) fails++;                                 /* 800,8 muestras por frame */
        printf("deriva %+.1f%%: salida=%ld (esperado %ld) vaciados=%lu recortados=%lu discontinuidades=%ld canales_distintos=%ld\n",
            drifts[d]*100,total_out,3600L*8008/10,a.underruns,a.dropped,gaps,bad);
        a.primed=0; a.count=0; a.rd=0;
    }
    printf(fails ? "\n%d FALLOS\n" : "\ntodo correcto\n", fails);
    return fails != 0;
}
