#  Build Commands

## Clean Build Directory

```
  cd /home/axon/source/mine/mixxx
  rm -rf build
  mkdir build
  cd build
```
## Configure CMake with Sndio Enabled
```
  cmake \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_MAKE_PROGRAM=/usr/local/bin/gmake \
      -DBUILD_BENCH=OFF \
      -DHID=OFF \
      -DKEYFINDER=OFF \
      -DSNDIO=ON \
      ..
```

## Build

```
  gmake -j4
```

## Install System-Wide
```
  doas gmake install
```
