#!/bin/sh
# Runs ON the QNX target. Starts/stops Orbitrace and the demo flight software.
# Usage: target-run.sh start [ground_ip] [-a] | stop | status      (-a: advise only)
BIN=/data/orbitrace/bin
LOG=/data/orbitrace
CSV=/data/orbitrace/opssat.csv

case "$1" in
  start)
    sh "$0" stop >/dev/null 2>&1
    GROUND=${2:-192.168.122.1}
    EXTRA=$3                          # e.g. -a: advise only (find and report, never act)
    mkdir -p $LOG
    nohup $BIN/orbitraced -g "$GROUND" $EXTRA > $LOG/orbitraced.log 2>&1 &
    sleep 1
    if [ -f $CSV ]; then
      nohup $BIN/fsw_launch $CSV > $LOG/fsw.log 2>&1 &
    else
      nohup $BIN/fsw_launch > $LOG/fsw.log 2>&1 &
    fi
    sleep 2
    echo "started: orbitraced (ground $GROUND) and flight software"
    ;;
  stop)
    slay -f fsw_launch 2>/dev/null
    for p in attitude_ctl nav_filter mode_mgr mem_scrub bus_server ai_detector hk_logger telemetry_replay campaign; do
      slay -f $p 2>/dev/null
    done
    slay -f orbitraced 2>/dev/null
    slay -f tracelogger 2>/dev/null
    rm -f /dev/shmem/orbitrace /dev/shmem/fsw_ctl
    echo "stopped"
    ;;
  status)
    $BIN/orbictl status
    ;;
  *)
    echo "usage: $0 start [ground_ip] | stop | status"
    exit 2
    ;;
esac
