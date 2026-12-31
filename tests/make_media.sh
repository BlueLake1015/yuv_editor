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
enc in8.yuv yuv420p h264.mxf $fast -c:v libx264 -bf 2 -g 25 -crf 12 & # FFmpeg reads it with the wrong times
enc in8.yuv yuv420p vc2.drc -c:v vc2 -strict -1 -f dirac &
# AVI marks frames that are left out with empty packets: 4, 5, 6, 14, 15, 16, ...
enc in8.yuv yuv420p dropped.avi -vf "select='not(between(mod(n,10),4,6))'" -fps_mode passthrough -c:v mjpeg -q:v 2 -pix_fmt yuvj420p &
# A size that no codec has, and 50 frames per second
"$ffmpeg" -nostdin -v error -y -f rawvideo -s 320x192 -r 50 -pix_fmt yuv420p -i in8.yuv $fast -vf pad=326:198 -c:v libx264 -bf 2 -g 25 -crf 12 odd.ts &
# This decoder changes its last picture instead of making a new one
enc in8.yuv yuv420p rpza.mov -c:v rpza &
"$ffmpeg" -nostdin -v error -y -f lavfi -i "sine=d=1" sound.wav &
# Pictures with a palette; the left half is transparent in the second one
"$ffmpeg" -nostdin -v error -y -f lavfi -i "color=0x20A0E0:s=320x192:r=25:d=0.4,drawbox=0:0:160:192:0xE04010:fill,format=rgb24,split[a][b];[a]palettegen=max_colors=8[p];[b][p]paletteuse" -c:v msrle palette.avi &
"$ffmpeg" -nostdin -v error -y -f lavfi -i "color=0x20A0E0:s=320x192:d=0.04,format=rgba,geq=r=r(X\,Y):g=g(X\,Y):b=b(X\,Y):a=255*gte(X\,160),split[a][b];[a]palettegen=max_colors=8[p];[b][p]paletteuse" -frames:v 1 transparent.png &
"$ffmpeg" -nostdin -v error -y -f lavfi -i "color=gray:s=320x192:r=10:d=3" -c:v mjpeg still.avi &
wait
# VP8 with hidden pictures, which here have their own time
for pass in 1 2; do
  "$ffmpeg" -nostdin -v error -y $size -pix_fmt yuv420p -i in8.yuv -c:v libvpx -b:v 1500k -auto-alt-ref 1 -lag-in-frames 16 -arnr-maxframes 5 \
    -g 60 -pass $pass -passlogfile vp8 alt.webm || echo "cannot make hidden.ivf"
done
[ -f alt.webm ] && "$ffmpeg" -nostdin -v error -y -i alt.webm -c copy -bsf:v setts=pts=N:dts=N hidden.ivf
rm -f alt.webm vp8-0.log
"$ffmpeg" -nostdin -v error -y -display_rotation -90 -i h264_bframes.mp4 -c copy rotated.mp4
# An edit list hides the frames before frame 20, which is no key frame
"$ffmpeg" -nostdin -v error -y -ss 0.8 -i h264_bframes.mp4 -t 2.4 -c copy cut.mp4
"$ffmpeg" -nostdin -v error -y -display_rotation -90 -display_hflip -i h264_bframes.mp4 -c copy mirrored.mp4
"$ffmpeg" -nostdin -v error -y -display_hflip -i h264_bframes.mp4 -c copy flipped.mp4
# Recordings that were put together, so that the time starts again
cat mpeg2.ts mpeg2.ts > joined.ts
cat mpeg2.vob mpeg2.vob mpeg2.vob > joined.vob
# What VLC opens and FFmpeg does not. One second each, because VLC plays in real time.
enc in8.yuv yuv420p short.mp4 $fast -frames:v 25 -c:v libx264 -bf 2 -crf 12
mkdir -p folder && cp short.mp4 folder/
tar czf archive.tar.gz short.mp4
if command -v zip > /dev/null; then rm -f archive.zip && zip -q archive.zip short.mp4; else echo "cannot make archive.zip"; fi
gzip -c odd.ts > odd.ts.gz
printf '#EXTM3U\n#EXTINF:1,Clip\nshort.mp4\n' > list.m3u
printf '[playlist]\nFile1=short.mp4\nNumberOfEntries=1\nVersion=2\n' > list.pls
printf '<asx version="3.0"><entry><ref href="short.mp4"/></entry></asx>' > list.asx
if command -v dvdauthor > /dev/null; then
  "$ffmpeg" -nostdin -v error -y $size -pix_fmt yuv420p -i in8.yuv -f lavfi -i sine=d=1 -vf pad=720:576 -target pal-dvd -frames:v 25 dvd.mpg
  echo '<dvdauthor dest="dvd"><vmgm/><titleset><titles><video format="pal"/><pgc><vob file="dvd.mpg"/></pgc></titles></titleset></dvdauthor>' > dvd.xml
  rm -rf dvd
  VIDEO_FORMAT=PAL dvdauthor -x dvd.xml 2> /dev/null || { echo "cannot make dvd"; rm -rf dvd; }
  rm -f dvd.mpg dvd.xml
else
  echo "cannot make dvd: dvdauthor is not installed"
fi
cat > list.xspf <<XSPF
<?xml version="1.0" encoding="UTF-8"?>
<playlist xmlns="http://xspf.org/ns/0/" version="1"><trackList><track><location>h264_bframes.mp4</location></track></trackList></playlist>
XSPF
rm -f in*.yuv gray.yuv ya.yuv
touch complete
