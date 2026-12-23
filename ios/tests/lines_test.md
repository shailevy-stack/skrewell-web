# lines_test: the app's line player (skr_lines.c) against the page's (recPlay)

The page plays three lines (FREE, STRETCH, and one that takes a control over part of its loop) with smoothing on,
is hidden (linesSnapshot), and both players go on for 20 s at 5–8 ms steps. Every value both apply is compared.
Result (2026-12-23): 2644 values each, largest difference 1e-6.

    gcc -O2 -I ../Skrewell/Audio -o /tmp/lt lines_test.c ../Skrewell/Audio/skr_lines.c -lm
    /tmp/lt snap.txt times.txt c.txt      # snap.txt, times.txt and the page's js.txt come from the page (Playwright),
                                          # see the session notes; the C side reads them and writes c.txt
