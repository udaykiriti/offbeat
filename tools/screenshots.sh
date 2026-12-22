#!/bin/bash
# Makes the README screenshots in docs/ from a made-up library, with nothing of yours read or written.
# Needs ffmpeg and a build: cmake --build build --target screenshots. Usage: tools/screenshots.sh [build dir]
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=$(realpath "${1:-$root/build}")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
music=$tmp/Music
export HOME=$tmp/home XDG_DATA_HOME=$tmp/data XDG_CONFIG_HOME=$tmp/config XDG_CACHE_HOME=$tmp/cache
mkdir -p "$HOME" "$XDG_DATA_HOME" "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" "$music"

# artist|album|year|cover colours|cover type|titles
albums='Paper Lanterns|Slow Harbour|2019|0x1d3557 0xe76f51 0xf4a261|radial|Lighthouse Keeper;Tidewater;Paper Boats;Harbour Lights;Rope and Pulley;Quiet Tide;Gull Song
Paper Lanterns|Night Ferry|2022|0x0b132b 0x5bc0be 0x3a506b|linear|Night Ferry;Fog Horn Waltz;The Last Crossing;Deck Chairs;Starboard;Salt in the Air;Coming Ashore
Mira Okafor|Glasshouse|2021|0x2d6a4f 0xb7e4c7 0xffd166|circular|Glasshouse;Small Hours;Orchid;Water Over Stone;Fernlight;Green Room;Under the Eaves
The Velvet Static|Tape Hiss Summer|2018|0xff6b6b 0xffd93d 0x6bcb77|spiral|Tape Hiss Summer;Cassette Heart;Rewind;Polaroid Sun;Static Bloom;Side B;Fade Out Slowly
The Velvet Static|Low Orbit|2023|0x240046 0x9d4edd 0xff9e00|radial|Low Orbit;Satellite Love;Re-entry;Moon Pool;Zero Gravity Kiss;Ground Control Calls;Splashdown
Kestrel Bay|Saltwater Hymns|2020|0x003049 0x669bbc 0xfdf0d5|linear|Saltwater Hymn;Breakwater;Gulls at Dawn;Lowtide Psalm;Driftwood;North Pier;Morning Fog
Juno & the Hollow Pines|Campfire Theory|2017|0x5f0f40 0xfb8b24 0xe36414|circular|Campfire Theory;Pine Smoke;Wild Clover;Lantern Road;Ember Kids;Tin Cup Moon;Woodsmoke Lullaby
DJ Marigold|Sunday Circuits|2024|0xf72585 0x4361ee 0x4cc9f0|spiral|Sunday Circuits;Neon Laundry;Bus Stop Disco;Coin Laundry Groove;Tram Lines;Sun Deck;Soft Reset
DJ Marigold|Afterglow Edits|2025|0xff8500 0xff0054 0x390099|radial|Afterglow;Late Checkout;Rooftop Static;Pool Lights;Taxi at Four;Slow Mirrorball;Elevator Down
Ishaan Varma|Monsoon Letters|2016|0x264653 0x2a9d8f 0xe9c46a|linear|Monsoon Letters;Chai at Six;Rain on Tin;Paper Kites;Wet Platform;Jasmine Window;Clay Roof
Northern Quiet|Snowfield|2015|0xcaf0f8 0x90e0ef 0x0077b6|circular|Snowfield;White Noise Pines;Thaw;Frost on Glass;Long Winter;Pale Sun;Meltwater
Northern Quiet|Polar Radio|2020|0x03045e 0x00b4d8 0xade8f4|spiral|Polar Radio;Aurora Call;Ice Road Home;Static on the Tundra;Midnight Sun;Whiteout;Signal Lost'

n=0
words=(Velvet Paper Hollow Golden Quiet Electric Silver Borrowed Midnight Painted Crooked Lonely Copper Winter Faded)
nouns=(Avenue Kites Engines Rooms Postcards Harbours Bicycles Comets Mornings Windows Orchards Signals Lanterns Rivers Stairs Gardens Clocks)
tone() {  # a tune that differs from every other one in pitch, tempo, timbre and noise; $1 seed, $2 seconds, $3 output, more ffmpeg options after
    local s=$1 d=$2 out=$3; shift 3
    local base=$((70 + (s * 53) % 500)) rate=$((1 + (s * 7) % 6)) k=$((1 + (s * 5) % 11)) k2=$((2 + (s * 3) % 7)) e=$((1 + s % 6)) h=0.$(((s * 3) % 9)) n=0.0$((2 + s % 7))
    local f="$base*pow(2,mod(floor(t*$rate)*$k+floor(t*$rate/8)*$k2,12)/12)"
    ffmpeg -nostdin -loglevel error -y -filter_complex "aevalsrc='0.3*exp(-$e*mod(t*$rate,1))*(sin(2*PI*$f*t)+$h*sin(4*PI*$f*t))+0.1*sin(2*PI*$base/2*t)':s=22050:d=$d[a];anoisesrc=r=22050:d=$d:c=pink:a=$n:seed=$s[b];[a][b]amix=inputs=2:normalize=0" "$@" "$out"
}
while IFS='|' read -r artist album year colours type titles; do
    dir=$music/$artist/$album
    mkdir -p "$dir"
    read -r c0 c1 c2 <<<"$colours"
    ffmpeg -nostdin -loglevel error -y -f lavfi -i "gradients=s=600x600:c0=$c0:c1=$c1:c2=$c2:nb_colors=3:type=$type:seed=$year" -frames:v 1 "$dir/cover.png"
    i=0
    IFS=';' read -ra list <<<"$titles"
    while [ ${#list[@]} -lt 12 ]; do  # three daily mixes need about 140 songs
        list+=("${words[(n + ${#list[@]} * 7) % ${#words[@]}]} ${nouns[(n * 3 + ${#list[@]} * 5) % ${#nouns[@]}]}")
    done
    for title in "${list[@]}"; do
        i=$((i + 1)) n=$((n + 1))
        file=$dir/$(printf '%02d' $i)\ $title.mp3
        tone $n $((150 + (n * 29) % 130)) "$file" -ac 1 -c:a libmp3lame -b:a 32k \
            -metadata title="$title" -metadata artist="$artist" -metadata album="$album" -metadata date="$year" -metadata track=$i &
        [ $((i % 4)) -ne 0 ] || wait  # four at a time
    done
    wait
done <<<"$albums"

# Copies for the duplicate finder: one re-encoded and renamed, one quieter and with other tags.
mkdir -p "$music/Downloads"
ffmpeg -nostdin -loglevel error -i "$music/Paper Lanterns/Slow Harbour/01 Lighthouse Keeper.mp3" -map_metadata -1 -c:a libvorbis -q:a 4 \
    -metadata title="lighthouse keeper" -metadata artist="paper lanterns" "$music/Downloads/lighthouse keeper (1).ogg"
ffmpeg -nostdin -loglevel error -i "$music/The Velvet Static/Tape Hiss Summer/02 Cassette Heart.mp3" -map_metadata -1 -af volume=0.6 -c:a flac \
    -metadata title="Track 03" "$music/Downloads/Track 03.flac"

# Pictures for two playlists.
ffmpeg -nostdin -loglevel error -y -f lavfi -i "gradients=s=800x500:c0=0x2b2d42:c1=0xef233c:c2=0xffb703:nb_colors=3:type=linear:seed=3" -frames:v 1 "$music/long-drive.png"
ffmpeg -nostdin -loglevel error -y -f lavfi -i "mandelbrot=s=600x600:start_scale=0.6" -frames:v 1 "$music/focus.png"

# Made-up lyrics that follow the song.
lrc() { local t=0 out=$1; shift; : >"$out"; for line; do printf '[%02d:%05.2f]%s\n' $((t / 60)) $((t % 60)) "$line" >>"$out"; t=$((t + 6)); done; }
lrc "$music/Mira Okafor/Glasshouse/01 Glasshouse.lrc" "" "I built a house of glass on the hill" "so I could watch the weather come in" \
    "every storm a postcard, every sun a song" "and nobody told me how the windows sing" "Glasshouse, glasshouse" "keep the light in, keep the cold out" \
    "I can see the whole town from my kitchen" "I can hear the trains when the wind turns south" "Glasshouse, glasshouse" "hold me while the evening settles" \
    "every pane a little mirror" "every mirror shows a different me" "Glasshouse, glasshouse" "keep the light in, keep the cold out" ""
lrc "$music/Paper Lanterns/Slow Harbour/01 Lighthouse Keeper.lrc" "" "Turn the lamp at half past nine" "count the ships that pass the line" \
    "every beam a kind of letter" "to the ones who sail in weather" "Lighthouse keeper, keep me near" "the sea is loud but I can hear you" ""

# In a mount namespace of its own, /home holds only a made-up user: the pictures show made-up paths, and
# nothing of yours can be read or written.
mkdir -p "$tmp/out"
cp "$build/screenshots" "$tmp/"
unshare -rm sh -c 'mount -t tmpfs none /home && mkdir -p /home/sam/Music /home/sam/.local/share/offbeat &&
    mount --bind "$1/Music" /home/sam/Music && cd /home/sam && HOME=/home/sam XDG_DATA_HOME=/home/sam/.local/share \
    XDG_CONFIG_HOME=/home/sam/.config XDG_CACHE_HOME=/home/sam/.cache QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=2 \
    exec "$1/screenshots" /home/sam/Music /home/sam/.local/share/offbeat/offbeat.db "$1/out"' sh "$tmp"
cp "$tmp/out"/*.png "$root/docs/"
ls -l "$tmp/out"
