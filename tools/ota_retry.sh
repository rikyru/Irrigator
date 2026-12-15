#!/bin/bash
# Retry Zigbee OTA of the irrigator via Z2M until it succeeds (max N attempts). Runs on the server (nohup).
# Usage: ota_retry.sh <ota path inside z2m container> [max_attempts]
OTA="${1:-/app/data/ota/irrigator_1.0.0.1_raw.ota}"; MAX="${2:-8}"
LOG=~/build_irrigator/ota_retry.log
source ~/.ha-cli.env
pub() { curl -s -o /dev/null -w "%{http_code}" -X POST -H "Authorization: Bearer $HA_TOKEN" -H "Content-Type: application/json" \
        -d "{\"topic\":\"$1\",\"payload\":$(python3 -c 'import json,sys;print(json.dumps(sys.argv[1]))' "$2")}" \
        http://localhost:8123/api/services/mqtt/publish; }
for n in $(seq 1 "$MAX"); do
  start=$(date -u +%Y-%m-%dT%H:%M:%SZ)
  echo "$(date '+%F %T') tentativo $n: avvio ($(pub zigbee2mqtt/bridge/request/device/ota_update/update "{\"id\":\"smart_irrigator_zb\",\"url\":\"$OTA\"}"))" >> "$LOG"
  while sleep 30; do
    r=$(docker logs --since "$start" zigbee2mqtt 2>&1 | grep -v tank1 | grep -E "OTA update of 'smart_irrigator_zb' failed|was OTA updated|Update of 0xe4b323fffead7594 successful" | tail -1)
    [ -n "$r" ] && break
  done
  echo "$(date '+%F %T') tentativo $n: $(echo "$r" | cut -c1-200)" >> "$LOG"
  docker logs --since "$start" zigbee2mqtt 2>&1 | grep "zh:controller:ota: OTA update of" | tail -1 | cut -c1-160 >> "$LOG"
  if echo "$r" | grep -q -E "was OTA updated|successful"; then echo "$(date '+%F %T') RIUSCITO" >> "$LOG"; break; fi
  sleep 60
done
# log di debug OTA di nuovo spenti
pub zigbee2mqtt/bridge/request/options '{"options":{"advanced":{"log_namespaced_levels":{}}}}' >/dev/null
echo "$(date '+%F %T') fine script" >> "$LOG"
