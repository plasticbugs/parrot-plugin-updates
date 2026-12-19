# test/midi-timed: a plugin for test/run.sh and sim/test.sh (main.c says what
# it does), with MIDI_TIMED on both sides of the port. Its cvcart_features()
# is what test/host/plugin.cmake reads to build it for this computer; it
# builds for the cart too, from a CMakeLists.txt that adds this folder.
add_executable(miditimed main.c)
parrotcart_screen(miditimed)
cvcart_features(miditimed MIDI_IN MIDI_OUT MIDI_TIMED)
cvcart_plugin(miditimed ID parrotcart.miditimed NAME "MIDI Timed Test" VERSION 1.0.0 BY "Parrot Cart"
              FILE MIDITIME.CVP)
