#include "MidiFile.h"
#include <iostream>
#include <iomanip>
#include <vector>
#include <sstream>
#include <string>
#include <set>

using namespace std;
using namespace smf;

string getTrackName(const MidiEventList& track);
void printTrackInfo(MidiFile& midifile, int track);
void printAllInfo(MidiFile& midifile, const string& filename);
void printHelp();

int main(int argc, char** argv) {
    bool allFlag = false;
    string trackStr = "";
    string filename = "";
    vector<string> args(argv, argv + argc);

    for (int i = 1; i < args.size(); ++i) {
        string& arg = args[i];
        if (arg == "-h" || arg == "--help") {
            printHelp();
            return 0;
        } else if (arg == "-a" || arg == "--all") {
            allFlag = true;
        } else if (arg == "-t" || arg == "--track") {
            if (i + 1 < args.size()) {
                trackStr = args[++i];
            } else {
                cerr << "Error: --track option requires an argument." << endl;
                printHelp();
                return 1;
            }
        } else if (arg[0] == '-') {
            cerr << "Error: Unknown option '" << arg << "'" << endl;
            printHelp();
            return 1;
        } else {
            if (filename != "") {
                cerr << "Error: Multiple MIDI files specified." << endl;
                printHelp();
                return 1;
            }
            filename = arg;
        }
    }

    if (filename == "") {
        cerr << "Error: No MIDI file specified." << endl;
        printHelp();
        return 1;
    }

    MidiFile midifile;
    if (!midifile.read(filename)) {
        cerr << "Error reading MIDI file: " << filename << endl;
        return 1;
    }
    midifile.linkNotePairs();

    if (allFlag) {
        printAllInfo(midifile, filename);
    } else if (trackStr != "") {
        stringstream ss(trackStr);
        int trackNum;
        vector<int> tracks;
        while (ss >> trackNum) {
            tracks.push_back(trackNum);
        }

        for (int track : tracks) {
            printTrackInfo(midifile, track);
        }
    } else {
        cout << "MIDI File: " << filename << endl;
        cout << "Track Count: " << midifile.getTrackCount() << endl;
        cout << "TPQ: " << midifile.getTicksPerQuarterNote() << endl;

        for (int i = 0; i < midifile.getTrackCount(); ++i) {
            cout << "Track " << i << endl;
            cout << "  Name: " << getTrackName(midifile[i]) << endl;
        }
    }

    return 0;
}

void printHelp() {
    cout << "Usage: mid2mml-test <midi_file> [options]" << endl;
    cout << endl;
    cout << "A tool to display information about a Standard MIDI File for diagnostics." << endl;
    cout << endl;
    cout << "Options:" << endl;
    cout << "  -a, --all" << endl;
    cout << "      Print all information about the MIDI file. This includes global file" << endl;
    cout << "      details and a detailed, event-by-event breakdown of each track." << endl;
    cout << endl;
    cout << "  -t, --track \"...\"" << endl;
    cout << "      Specify one or more track numbers for detailed analysis. Provide a" << endl;
    cout << "      space-separated list of track indices (e.g., -t \"0 2 5\")." << endl;
    cout << endl;
    cout << "  -h, --help" << endl;
    cout << "      Display this help message." << endl;
}

string getTrackName(const MidiEventList& track) {
    for (int i = 0; i < track.size(); ++i) {
        if (track[i].isMeta() && track[i].getMetaType() == 0x03) {
            return track[i].getMetaContent();
        }
    }
    return "Unnamed Track";
}

void printTrackInfo(MidiFile& midifile, int track) {
    if (track < 0 || track >= midifile.getTrackCount()) {
        cerr << "Invalid track number: " << track << endl;
        return;
    }

    MidiEventList& events = midifile[track];
    if (events.size() == 0) {
        cout << "-------------------------------------------------" << endl;
        cout << "Track " << track << endl;
        cout << "  Name: " << getTrackName(events) << endl;
        cout << "  Track is empty." << endl;
        return;
    }

    int noteCount = 0;
    double startTime = -1;
    double endTime = 0;

    for (int i=0; i<events.size(); ++i) {
        if (events[i].isNoteOn()) {
            noteCount++;
            if (startTime < 0 || events[i].tick < startTime) {
                startTime = events[i].tick;
            }
            double endTick = events[i].tick + events[i].getTickDuration();
            if (endTick > endTime) {
                endTime = endTick;
            }
        }
    }

    if (noteCount == 0) {
        cout << "-------------------------------------------------" << endl;
        cout << "Track " << track << endl;
        cout << "  Name: " << getTrackName(events) << endl;
        cout << "  No notes found in this track." << endl;
        return;
    }

    double trackDuration = endTime - startTime;
    int tpq = midifile.getTicksPerQuarterNote();

    int numerator = 4;
    int denominator = 4;
    for (int i=0; i<midifile[0].size(); ++i) {
        if (midifile[0][i].isTimeSignature()) {
            numerator = midifile[0][i][3];
            denominator = 1 << midifile[0][i][4];
            break;
        }
    }

    double beatsPerBar = (double)numerator;
    double trackBars = (trackDuration / tpq) / beatsPerBar;

    cout << "-------------------------------------------------" << endl;
    cout << "Track " << track << endl;
    cout << "  Name: " << getTrackName(events) << endl;
    cout << "  Note Count: " << noteCount << endl;
    cout << "  Duration: " << trackDuration << " ticks" << endl;
    cout << "  Duration in bars: " << trackBars << " (assuming " << numerator << "/" << denominator << " time and " << tpq << " TPQ)" << endl;

    cout << "  Notes:" << endl;
    cout << "    Start Tick | End Tick   | Duration   | Pitch" << endl;
    for (int i=0; i<events.size(); ++i) {
        if (events[i].isNoteOn()) {
            cout << "    " << setw(10) << events[i].tick
                 << " | " << setw(10) << events[i].tick + events[i].getTickDuration()
                 << " | " << setw(10) << events[i].getTickDuration()
                 << " | " << setw(5) << (int)events[i].getKeyNumber() << endl;
        }
    }
}

void printAllInfo(MidiFile& midifile, const string& filename) {
    cout << "===== MIDI File Analysis =====" << endl;
    cout << "Filename: " << filename << endl;
    cout << "Track Count: " << midifile.getTrackCount() << endl;
    cout << "TPQ: " << midifile.getTicksPerQuarterNote() << endl;
    cout << "==============================" << endl;

    for (int i=0; i<midifile.getTrackCount(); ++i) {
        cout << "\n===== Track " << i << " =====" << endl;
        cout << "  Name: " << getTrackName(midifile[i]) << endl;
        MidiEventList& track = midifile[i];
        cout << "Event Count: " << track.size() << endl;
        for (int j=0; j<track.size(); ++j) {
            MidiEvent& event = track[j];
            cout << "Tick: " << setw(6) << event.tick << " | ";
            if (event.isNoteOn()) {
                cout << "Note On   | Ch: " << setw(2) << event.getChannel() + 1
                     << " | Pitch: " << setw(3) << (int)event.getKeyNumber()
                     << " | Vel: " << setw(3) << (int)event.getVelocity()
                     << " | Dur: " << event.getTickDuration() << endl;
            } else if (event.isNoteOff()) {
                cout << "Note Off  | Ch: " << setw(2) << event.getChannel() + 1
                     << " | Pitch: " << setw(3) << (int)event.getKeyNumber()
                     << " | Vel: " << setw(3) << (int)event.getVelocity() << endl;
            } else if (event.isController()) {
                cout << "Control   | Ch: " << setw(2) << event.getChannel() + 1
                     << " | Num: " << setw(3) << (int)event.getControllerNumber()
                     << " | Val: " << setw(3) << (int)event.getControllerValue() << endl;
            } else if (event.isMeta()) {
                cout << "Meta      | Type: 0x" << setw(2) << setfill('0') << hex << (int)event.getMetaType() << dec << setfill(' ');
                if (event.isTempo()) {
                    cout << " (Tempo) | BPM: " << event.getTempoBPM();
                } else if (event.isTimeSignature()) {
                    int num, den;
                    num = event[3];
                    den = 1 << event[4];
                    cout << " (Time Sig)| " << num << "/" << den;
                } else if (event.getMetaType() == 0x03) {
                    cout << " (Track Name) | " << event.getMetaContent();
                } else if (event.getMetaType() == 0x01) {
                    cout << " (Text) | " << event.getMetaContent();
                } else {
                     cout << " | Size: " << event.getMetaContent().size();
                }
                cout << endl;
            } else if (event.isPitchbend()) {
                cout << "PitchBend | Ch: " << setw(2) << event.getChannel() + 1
                     << " | Val: " << setw(5) << (event.getP1() | (event.getP2() << 7)) << endl;
            } else if (event.isPatchChange()) {
                cout << "ProgChange| Ch: " << setw(2) << event.getChannel() + 1
                     << " | Prog: " << setw(3) << (int)event.getP1() << endl;
            } else {
                cout << "Other     | Command: 0x" << hex << (int)event.getCommandByte() << dec << endl;
            }
        }
    }
}
