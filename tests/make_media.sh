#!/bin/bash
# Makes the test clips: make_media.sh <directory> <test_media> [ffmpeg]
# Encoders that FFmpeg does not have are left out; the tests say so.
set -e
dir=$1 tool=$2 ffmpeg=${3:-ffmpeg}
mkdir -p "$dir" && cd "$dir"
[ -f complete ] && exit 0
"$tool" write in8.yuv yuv420p 100
"$tool" write in10.yuv yuv420p10le 100
"$tool" write in12.yuv yuv444p12le 100
"$tool" write in422.yuv yuv422p10le 100
"$tool" write gray.yuv gray 100
"$tool" write ya.yuv ya8 1
size="-f rawvideo -s 320x192 -r 25"
enc() { # <input> <format> <output> <options>
  local in=$1 format=$2 out=$3; shift 3
  "$ffmpeg" -nostdin -v error -y $size -pix_fmt $format -i $in "$@" "$out" || { echo "cannot make $out"; rm -f "$out"; }
}
fast="-threads 2"
enc in8.yuv yuv420p h264_bframes.mp4 $fast -c:v libx264 -bf 3 -g 30 -crf 12 -pix_fmt yuv420p &
enc in8.yuv yuv420p h264_opengop.mkv $fast -c:v libx264 -bf 3 -g 20 -x264-params open-gop=1 -crf 12 &
enc in8.yuv yuv420p h264.ts $fast -c:v libx264 -bf 3 -g 25 -crf 12 &
enc in8.yuv yuv420p raw.h264 $fast -c:v libx264 -bf 3 -g 25 -crf 12 &
enc in10.yuv yuv420p10le hevc10.mkv -c:v libx265 -x265-params log-level=error:pools=2:keyint=30 -crf 12 &
enc in10.yuv yuv420p10le hdr10.mkv -c:v libx265 -x265-params "log-level=error:pools=2:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:range=limited:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1200,300" -crf 20 &
enc in8.yuv yuv420p mpeg2.ts -c:v mpeg2video -bf 2 -g 15 -b:v 6M &
enc in8.yuv yuv420p mpeg2.vob -c:v mpeg2video -bf 2 -g 15 -b:v 6M &
enc in8.yuv yuv420p mpeg4.avi -c:v mpeg4 -bf 2 -g 30 -q:v 2 &
enc in8.yuv yuv420p vp9.webm -c:v libvpx-vp9 -cpu-used 8 -deadline realtime -b:v 2M -g 40 -threads 2 &
enc in422.yuv yuv422p10le prores.mov -c:v prores_ks -threads 2 &
enc in12.yuv yuv444p12le ffv1_444p12.mkv -c:v ffv1 &
enc in8.yuv yuv420p mjpeg.avi -c:v mjpeg -q:v 2 -pix_fmt yuvj420p &
enc in8.yuv yuv420p wmv2.asf -c:v wmv2 -b:v 3M &
enc in10.yuv yuv420p10le y4m10.y4m -strict -1 -f yuv4mpegpipe &
enc gray.yuv gray gray.mkv -c:v ffv1 &
enc in8.yuv yuv420p flv.flv $fast -c:v libx264 -bf 2 -crf 12 &
enc in8.yuv yuv420p vfr.mkv $fast -c:v libx264 -bf 2 -crf 12 -vf "select='not(mod(n,2))',settb=1/1000,setpts='40*(N+5*floor(N/10))'" -fps_mode passthrough &
enc in8.yuv yuv420p rgb.png -frames:v 1 -pix_fmt rgb24 &
enc ya.yuv ya8 gray_alpha.png -frames:v 1 &
"$ffmpeg" -nostdin -v error -y -f lavfi -i "sine=d=1" sound.wav &
"$ffmpeg" -nostdin -v error -y -f lavfi -i "color=gray:s=320x192:r=10:d=3" -c:v mjpeg still.avi &
wait
"$ffmpeg" -nostdin -v error -y -display_rotation -90 -i h264_bframes.mp4 -c copy rotated.mp4
# An edit list hides the frames before frame 20, which is no key frame
"$ffmpeg" -nostdin -v error -y -ss 0.8 -i h264_bframes.mp4 -t 2.4 -c copy cut.mp4
cat > list.xspf <<XSPF
<?xml version="1.0" encoding="UTF-8"?>
<playlist xmlns="http://xspf.org/ns/0/" version="1"><trackList><track><location>h264_bframes.mp4</location></track></trackList></playlist>
XSPF
rm -f in*.yuv gray.yuv ya.yuv
touch complete
