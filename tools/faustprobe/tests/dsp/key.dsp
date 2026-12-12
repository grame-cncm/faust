// A voice that holds its key while its gate is up: which note a voice plays.
process = hslider("key", 0, 0, 127, 1) * button("gate");
