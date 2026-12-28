#!/bin/bash
# Solo métricas de energía y fluidez. No transmitir registros ni nombres de equipos.
set -eu
data="${QVB_DATA:-$(defaults read local.questvrbridge.app dataDir 2>/dev/null || true)}"
if [[ -z "$data" ]]; then
  data="$HOME/Library/Application Support/QuestVRBridge"
  if [[ -d "$HOME/Documents/QuestVRBridge/prototipo/motor" ]]; then data="$HOME/Documents/QuestVRBridge/prototipo"; fi
fi
echo "===== BATERÍA VRmin ====="
found=0
for file in servidor_anterior.log servidor.log; do
  path="$data/logs/$file"
  [[ -r "$path" ]] || continue
  grep -E "xrEndFrame error|XR recuperación|XR vista Inicio" "$path" | tail -12 || true
  if LC_ALL=C awk -v label="$file" '
    function report(    kind) {
      if (!block) return
      kind = cable ? "enchufado" : "sin alimentación externa"
      printf "  %s · n=%d · %d%% → %d%% · máxima %s\n",kind,block,startLevel,last,blockPeak?sprintf("%.1f °C",blockPeak):"s/d"
      if(!cable && elapsed>=300000 && startLevel>last)
        printf "    %.1f min medidos · %.1f puntos porcentuales/h (estimación)\n",elapsed/60000,(startLevel-last)*3600000/elapsed
      block=0; blockPeak=0; elapsed=0
    }
    /Procesador gráfico .*lugar [0-9]+ .*ventanas [0-9]+ .*manos [0-9]+/ {
      sub(/^.*lugar /,""); room=$1+0
      sub(/^.*ventanas /,""); panels=$1+0
      redraw=-1
      if(match($0,/[0-9]+ redibujadas/)) redraw=substr($0,RSTART,RLENGTH)+0
      sub(/^.*manos /,""); hands=$1+0
      if(room+panels+hands>0) {
        pendingN++; pendingRoom+=room; pendingWins+=panels; pendingHands+=hands
        if(redraw>=0) { pendingRate+=redraw; pendingRates++ }
        gpuN++; rooms+=room; wins+=panels; palms+=hands
        if(room+panels+hands>peakGPU) peakGPU=room+panels+hands
      } else missingGPU++
    }
    /GPU sin medición/ { missingGPU++; pendingN=100 }
    /Sala .*: [0-9.]+ ms por cuadro para armarla/ {
      sub(/^.*: /,"")
      renderMs+=$1; renderN++
      if ($1+0>renderPeak) renderPeak=$1+0
    }
    {
      line=tolower($0)
      if (line ~ /(shader|egl_|gl_out_of_memory|framebuffer|aurora:|xrendframe|xr_error_)/ && line ~ /(error|fail|no se pudo|gl_out_of_memory)/) renderErrors++
    }
    /Juego VR: entrada / {
      sub(/^.*Juego VR: entrada /,"")
      gameIn+=$1; gameOut+=$4; gameWait+=$8; gameErrors+=$13; gameN++
    }
    /Escritorio: decodificador liberado/ { freed++; desk=0 }
    /Escritorio de la Mac en la app: [0-9]+x[0-9]+/ { desk=1; setups++ }
    /App nativa: visor .*sala visible .*escritorio [0-9]+\/[0-9]+ por s/ {
      if(desk && match($0,/escritorio [0-9]+\/[0-9]+ por s/)) {
        pair=substr($0,RSTART,RLENGTH); sub(/^escritorio /,"",pair)
        split(pair,frames,"/")
        received+=frames[1]+0; decoded+=frames[2]+0; intervals++
        if(frames[1]+0<=1 && frames[2]+0<=1) quiet++
      }
    }
    /Teclado real: se ve/ { kb=1; changed=1; known=1 }
    /Teclado real: se esconde/ { kb=0; changed=1; known=1 }
    /App nativa: visor [0-9]+ fps/ {
      sub(/^.*App nativa: visor /,""); fps=$1+0
      # Descartar intervalos de transición, inicio y juego.
      if (known && !changed && fps>0 && fps<=120 && /sala visible/ && /escritorio [1-9][0-9]*\/[1-9]/) {
        total[kb]+=fps; count[kb]++
      }
      changed=0
    }
    /Manos visibles por cuadro · VRmin [0-9]+ · Meta [0-9]+ · total [0-9]+/ {
      sub(/^.*Manos visibles por cuadro · VRmin /,"")
      vr=$1+0; meta=$4+0; shown=$7+0
      if(shown>0 && vr+meta<=shown) {
        vrTotal+=vr; metaTotal+=meta; framesTotal+=shown
        recentVR+=vr; recentMeta+=meta; recentFrames+=shown; batches++
      }
    }
    /Batería: [0-9]+ %/ {
      sub(/^.*Batería: /,""); level=$1+0
      if (level>100) next
      connected = /\(cargando\)/ || /\(enchufado/
      # Solo asignar corriente a intervalos estables, con manos visibles y sin cable.
      if(!connected && !/juego sí/ && recentFrames>0 && batches>=4 && batches<=7 &&
         (recentVR>=.8*recentFrames || recentMeta>=.8*recentFrames) &&
         match($0,/[0-9]+[.][0-9]+ A /)) {
        amps=substr($0,RSTART,RLENGTH)+0
        hz= /ritmo OpenXR 90 Hz/ ? 90 : /ritmo OpenXR 72 Hz/ ? 72 : 0
        if(amps>0 && amps<10 && hz) {
          mode=(recentVR>recentMeta?"VRmin":"Meta") " · " hz " Hz" (/reducción térmica activa/?" · limitada":" · normal")
          amperes[mode]+=amps; samples[mode]++
        }
      }
      recentVR=recentMeta=recentFrames=batches=0
      if (!n) { first=level; print label " · tramos según alimentación" }
      stamp=0
      if(match($0,/reloj ms [0-9]+/)) stamp=substr($0,RSTART+9,RLENGTH-9)+0
      if(block && (connected!=cable || (stamp>0)!=(prevStamp>0) ||
          (stamp>0 && (stamp<=prevStamp || stamp-prevStamp>45000)))) report()
      if(block && stamp>0) elapsed+=stamp-prevStamp
      prevStamp=stamp
      if(!connected && !/juego sí/ && match($0,/espacio [0-9]+/)) {
        scene=substr($0,RSTART+8,RLENGTH-8)+0
        landscape=scene==28?"Ciudad":scene==24?"Siroco":scene==20?"Autocine":scene==21?"Refugio alpino":scene==22?"Muelle al alba":scene==23?"Cueva del valle":scene==19?"Órbita":scene==18?"Aurora":scene==3?"Cuarto":"Lugar " scene
        if(match($0,/ritmo OpenXR [0-9]+ Hz/)) {
          rate=substr($0,RSTART+13,RLENGTH-13)+0
          if(rate>0 && match($0,/[0-9]+[.][0-9]+ A /)) {
            current=substr($0,RSTART,RLENGTH)+0
            category=landscape " · " rate " Hz" (/reducción térmica activa/?" · limitada":" · normal")
            if(current>0 && current<10) {
              if(/lectura sí/) category=category " · lectura"
              else if(/lectura no/) category=category " · fuera de lectura"
              if(match($0,/formato (normal|21x9|32x9)/)) category=category " · " substr($0,RSTART+8,RLENGTH-8)
              if(/ · cine sí/) category=category " · cine"
              if(match($0,/modo teclado [0-3]/)) {
                kbMode=substr($0,RSTART+RLENGTH-1,1)+0
                category=category " · teclado " (kbMode==0?"Auto":kbMode==1?"Escribir":kbMode==2?"Fijar":"Ocultar")
              }
              currents[category]+=current; readings[category]++
              if(match($0,/escala fondo [0-9]+%/)) {
                pct=substr($0,RSTART+13,RLENGTH-14)+0
                if(pct>0 && pct<=100) {
                  scaleSum[category]+=pct
                  scaleCount[category]++
                }
              }
            }
          }
        }
      }
      if (!block) { startLevel=level; cable=connected }
      block++

      last=level; n++
      if (connected) plugged++
      if (match($0,/batería [0-9]+[.][0-9]+/)) {
        t=substr($0,RSTART,RLENGTH); sub(/^batería /,"",t)
        if (match($0,/EXTRA_TEMPERATURE -?[0-9]+/)) {
          raw=substr($0,RSTART,RLENGTH); sub(/^EXTRA_TEMPERATURE /,"",raw)
          rawN++; if(raw+0>peakRaw) peakRaw=raw+0
          if((t+0)*10-raw>0.51 || raw-(t+0)*10>0.51) bad++
        }
        if (/salud Android 3 /) overheat++
        if (match($0,/descartes secundarios [0-9]+/)) {
          d=substr($0,RSTART,RLENGTH); sub(/^descartes secundarios /,"",d)
          skips+=d; skipN++
        }
        # Hasta tres intervalos de GPU de 10 s antes de la muestra de batería.
        if(pendingN>0 && pendingN<=3 && !connected && t+0>0 && !/juego sí/) {
          group=(t+0>=50)
          ng[group]+=pendingN; rg[group]+=pendingRoom; wg[group]+=pendingWins; hg[group]+=pendingHands
          freq[group]+=pendingRate; rateN[group]+=pendingRates
        }
        if (t+0>blockPeak) blockPeak=t+0
        if (t+0>maxT) maxT=t+0
        if (t+0>=50) { hot++; if (connected) hotPlug++ }
        if (t+0>=55) veryHot++

      }
      pendingN=pendingRoom=pendingWins=pendingHands=pendingRate=pendingRates=0
      if (match($0,/estado térmico Android [0-6]/)) {
        v=substr($0,RSTART+RLENGTH-1,1); if (!thermal || v+0>peak) peak=v+0; thermal=1
      }
      if (/reducción térmica (activa|inactiva)/) { tracked++; if (/reducción térmica activa/) limited++ }
      if (/cámaras activas 2/) stereo++
      if (/passthrough sí/) pt++
      if (/ritmo OpenXR 72 Hz/) low++
      if (/ritmo OpenXR 90 Hz/) high++
    }
    END {
      if(!gameN && !n && !count[0] && !count[1] && !renderN && !renderErrors && !gpuN && !missingGPU && !freed && !setups) exit 1
      if(gameN) printf "%s · Juegos · %.1f recibidos/s · %.1f decodificados/s · %d omitidos esperando cuadro clave · errores de códec %d (n=%d)\n",label,gameIn/gameN,gameOut/gameN,gameWait,gameErrors,gameN
      for(cat in readings) {
        printf "Visor sin cable · %s · %.2f A (n=%d)",cat,currents[cat]/readings[cat],readings[cat]
        if(scaleCount[cat]) printf " · escala media del fondo %.1f%% (n=%d)",scaleSum[cat]/scaleCount[cat],scaleCount[cat]
        print ""
      }
      if(framesTotal) printf "Manos visibles · VRmin %.1f %% · Meta %.1f %% · sin manos %.1f %% de %d cuadros\n",100*vrTotal/framesTotal,100*metaTotal/framesTotal,100*(framesTotal-vrTotal-metaTotal)/framesTotal,framesTotal
      for(mode in samples) printf "Consumo del visor sin cable con manos %s · %.2f A (n=%d)\n",mode,amperes[mode]/samples[mode],samples[mode]
      if(setups || freed) printf "%s · decodificador de escritorio · configuraciones %d · liberaciones por cierre %d\n",label,setups,freed
      if(intervals) printf "  Escritorio · %.1f recibidos/s · %.1f decodificados/s · intervalos de hasta 1 cuadro/s %d de %d\n",received/intervals,decoded/intervals,quiet,intervals
      if(gpuN) printf "%s · GPU en ms/s · ambiente %.1f · ventanas %.1f · manos %.1f · máximo conjunto %.0f (n=%d)\n",label,rooms/gpuN,wins/gpuN,palms/gpuN,peakGPU,gpuN
      for(i=0;i<=1;i++) if(ng[i])
        printf "  Sin cable · %s · GPU previa en ms/s · ambiente %.1f · ventanas %.1f · manos %.1f · redibujos/s %s (n=%d)\n",i?"50 °C o más":"menos de 50 °C",rg[i]/ng[i],wg[i]/ng[i],hg[i]/ng[i],rateN[i]?sprintf("%.1f",freq[i]/rateN[i]):"s/d",ng[i]
      if(missingGPU) printf "Intervalos GPU sin datos útiles %d\n",missingGPU
      if(rawN) printf "Android · máximo bruto %d décimas · conversiones inconsistentes %d/%d · avisos de sobrecalentamiento %d\n",peakRaw,bad,rawN,overheat
      if(skipN) printf "Cuadros secundarios obsoletos omitidos %d (n=%d)\n",skips,skipN
      if(renderN) printf "%s · CPU de ambientes %.2f ms por cuadro de media, pico de medias %.2f ms (n=%d)\n",label,renderMs/renderN,renderPeak,renderN
      if(renderErrors) printf "%s · posibles errores gráficos en el registro %d\n",label,renderErrors
      if(n) {
      report()
      printf "Lecturas de 50 °C o más %d (enchufado %d, sin alimentación externa %d) · de 55 °C o más %d\n",hot,hotPlug,hot-hotPlug,veryHot

      printf "%s · n=%d · %d%% → %d%% · enchufado en %d\n",label,n,first,last,plugged
      printf "Temperatura máxima de batería %s · estado térmico máximo %s\n",maxT?sprintf("%.1f °C",maxT):"s/d",thermal?peak "/6":"s/d"
      if (tracked) printf "Reducción térmica activa en %d de %d lecturas compatibles\n",limited,tracked
      printf "Muestras con dos cámaras %d · passthrough %d · 72 Hz %d · 90 Hz %d\n",stereo,pt,low,high
      }
      for(i=0;i<=1;i++) if(count[i])
        printf "%s · escritorio y teclado %s · %.1f FPS medios (n=%d)\n",label,i?"visible":"oculto",total[i]/count[i],count[i]
    }' "$path"; then found=1; fi
done
if [[ "$found" == 0 ]]; then echo "No hay muestras de batería en los dos últimos registros."; fi
echo "===== FIN BATERÍA ====="
