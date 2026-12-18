# ScrollClick

Turn mouse wheel scrolling into left clicks, with adjustable timing, direction, and click count.

Build on Linux or FreeBSD with GTK 3 and libevdev:

```sh
c++ -O2 -std=c++17 scrollclick.cpp -o scrollclick $(pkg-config --cflags --libs gtk+-3.0 libevdev) -pthread
```

Windows, macOS, and X11 build commands are at the top of `scrollclick.cpp`. X11 keeps normal scrolling enabled.
