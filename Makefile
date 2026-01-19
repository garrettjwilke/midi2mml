# Application names (output binaries)
APP = midi2mml
APP_TEST = midi2mml-test

# Main source files
MAIN_SRC = midi2mml.cpp
MAIN_SRC_TEST = midi2mml-test.cpp

# Directories
SRC_DIR = src
INC_DIR = inc
MIDIFILE_DIR = $(INC_DIR)/midifile

# Compiler settings
CXX = g++
CXXFLAGS = -std=c++11 -O2 -I. -I$(MIDIFILE_DIR)/include

# Midifile library sources
MIDIFILE_SRCS = $(MIDIFILE_DIR)/src/MidiFile.cpp \
                $(MIDIFILE_DIR)/src/MidiEvent.cpp \
                $(MIDIFILE_DIR)/src/MidiEventList.cpp \
                $(MIDIFILE_DIR)/src/MidiMessage.cpp \
                $(MIDIFILE_DIR)/src/Binasc.cpp \
                $(MIDIFILE_DIR)/src/Options.cpp

# Application sources
SRCS = $(SRC_DIR)/$(MAIN_SRC) $(MIDIFILE_SRCS)
SRCS_TEST = $(SRC_DIR)/$(MAIN_SRC_TEST) $(MIDIFILE_SRCS)

.PHONY: all clean

all: $(APP) $(APP_TEST)

$(APP): $(SRCS)
	$(CXX) $(CXXFLAGS) -o $@ $^

$(APP_TEST): $(SRCS_TEST)
	$(CXX) $(CXXFLAGS) -o $@ $^

clean:
	rm -f $(APP) $(APP_TEST)
