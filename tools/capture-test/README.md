# Frame captures

Test builds of the DX add-on (1.0.79-t2) can keep six game frames in a row with the motion vectors and depth the game gave
for them: Ctrl+Shift+G, 3 s later. Each frame is a `BFICapture_<date>_<time>_<n>.bfc` beside the log; only the middle of the
screen is kept. `g++ -O2 unpack.cpp -o unpack`, then `./unpack file.bfc out` gives its header (`out.txt`) and the raw values.

`interpolate.py` draws the moment between two captured frames with the presenter's own shader, and `cost.py` counts its texture
reads per pixel: a change there has to be weighed before it goes into a build. Both need what `tools/picture-test` needs.
