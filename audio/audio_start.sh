#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Usage: audio-start [headphone|speaker|auto]
set -eu
output=${1:-headphone}
case "$output" in headphone|speaker|auto) ;; *) echo 'Usage: audio_start.sh [headphone|speaker|auto]' >&2; exit 2;; esac
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tools_dir=$script_dir
if [ ! -r "$tools_dir/audio_setup.sh" ]; then
    tools_dir=/home/audio_test
fi
release=$(uname -r)
module_dir=/lib/modules/$release/extra/alpha-audio
if [ ! -d "$module_dir" ]; then
    module_dir=/usr$module_dir
fi
if [ ! -d "$module_dir" ] && [ "$tools_dir" = "$script_dir" ]; then
    module_dir=$script_dir
fi

load_module()
{
    name=$1
    file=$2
    # Covers already loaded modules and built-in drivers with a sysfs entry.
    if [ -d "/sys/module/$name" ]; then
        return 0
    fi
    if [ ! -r "$module_dir/$file" ]; then
        echo "Missing audio module for kernel $release: $module_dir/$file" >&2
        return 1
    fi
    if ! insmod "$module_dir/$file"; then
        [ -d "/sys/module/$name" ] || return 1
    fi
}

load_module imx_sdma imx-sdma.ko
load_module snd_soc_fsl_utils snd-soc-fsl-utils.ko
load_module snd_soc_fsl_sai snd-soc-fsl-sai.ko
load_module alpha_audio alpha_audio.ko

# ASoC may finish deferred probing after insmod returns. Do not assume card 0/1.
find_card()
{
    card=
    for idfile in /proc/asound/card[0-9]*/id; do
        [ -r "$idfile" ] || continue
        read -r id < "$idfile" || continue
        case "$id" in
            *wm8960*|*WM8960*)
                number=${idfile%/id}
                number=${number##*/card}
                if [ -n "$card" ]; then
                    echo 'Multiple WM8960 cards found; configure explicitly with audio_setup.sh.' >&2
                    return 2
                fi
                card=$number
                ;;
        esac
    done
    [ -n "$card" ]
}

attempt=0
while :; do
    if find_card; then
        break
    else
        rc=$?
        [ "$rc" -eq 1 ] || exit "$rc"
    fi
    if [ "$attempt" -ge 10 ]; then
        echo 'WM8960 card not registered; check dmesg and /proc/asound/cards.' >&2
        exit 1
    fi
    attempt=$((attempt + 1))
    sleep 1
done

if [ ! -c "/dev/snd/controlC$card" ] || [ ! -c "/dev/snd/pcmC${card}D0p" ]; then
    # Useful on systems using mdev rather than an automatically mounted devtmpfs.
    if command -v mdev >/dev/null 2>&1; then mdev -s; fi
fi
if [ ! -c "/dev/snd/controlC$card" ] || [ ! -c "/dev/snd/pcmC${card}D0p" ]; then
    echo "Missing ALSA device nodes for card $card; check /dev mount and mdev." >&2
    exit 1
fi
sh "$tools_dir/audio_setup.sh" "$card" "$output" mic
echo "Audio ready: /dev/snd/pcmC${card}D0p ($output)"
