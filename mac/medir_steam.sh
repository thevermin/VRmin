#!/bin/bash
# En qué gasta procesador la Mac mientras Steam baja un juego:  bash mac/medir_steam.sh   (con la descarga andando)
# Mide 30 segundos, y mira dos segundos por dentro los tres programas de Wine que más gastan. No cambia nada.
D="${QVB_DATA:-$(defaults read local.questvrbridge.app dataDir 2>/dev/null)}"
if [ -z "$D" ] && [ -d "$HOME/Documents/QuestVRBridge/prototipo/motor" ]; then D="$HOME/Documents/QuestVRBridge/prototipo"; fi
L="${D:-$HOME/Library/Application Support/QuestVRBridge}/logs"
A="$(mktemp)"; B="$(mktemp)"
echo "Midiendo 30 segundos…"
ps -axo pid=,time=,command= > "$A"; sleep 30; ps -axo pid=,time=,command= > "$B"
# (por ciento de un núcleo: 100 es un núcleo entero)
awk 'function s(t,  a,n,r,i){n=split(t,a,/[:]/);r=0;for(i=1;i<=n;i++)r=r*60+a[i];return r}
  NR==FNR{t[$1]=s($2);next}
  ($1 in t){c=$0;sub(/^ *[0-9]+ +[0-9:.]+ +/,"",c);printf "%6.1f  %s  %s\n",(s($2)-t[$1])/30*100,$1,substr(c,1,110)}' "$A" "$B" |
  sort -rn | head -14 | tee "$L/medir_steam.log"
grep -iE 'steam|wineserver|[a-z]:\\' "$L/medir_steam.log" | head -3 | while read -r _ pid _; do
  sample "$pid" 2 -file "$L/medir_steam_$pid.txt" > /dev/null 2>&1
done
rm -f "$A" "$B"
echo "Guardado en $L/medir_steam.log"
