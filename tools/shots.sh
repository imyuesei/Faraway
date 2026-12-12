#!/bin/sh
# Build the desktop harness and render reference screenshots into tools/out/.
set -e
cd "$(dirname "$0")"
mkdir -p out
cc -O2 -ffast-math -Wall -Wno-unused-function -o out/faraway_shot desktop_main.c \
   ../app/src/main/cpp/game.c ../app/src/main/cpp/world.c ../app/src/main/cpp/character.c -lEGL -lGLESv2 -lm
# name           yaw    pitch dist  px   pz  pyaw  joyx joyy secs
shot() { out/faraway_shot out/$1.ppm 1280 720 $2 $3 $4 $5 $6 $7 $8 $9 ${10}; }
shot back        3.1416 0.16  5.2   0    6   3.1416 0   0   1.0
shot front       0.0    0.10  4.2   0    6   3.1416 0   0   1.0
shot walk        3.1416 0.16  5.2   0    6   3.1416 0   1   0.8
shot strafe      3.1416 0.16  5.2   0    6   3.1416 1   0   0.8
shot shore       2.2    0.12  5.0   -20  -21 2.2    0   0   1.0
shot meadow      0.9    0.25  5.5   -8   -2  0.9    0   0   1.0
shot wide        2.4    0.45  24.0  0    6   3.1416 0   0   1.0
for f in out/*.ppm; do python3 -c "import sys;from PIL import Image;Image.open(sys.argv[1]).save(sys.argv[1][:-4]+'.png')" "$f"; rm "$f"; done
