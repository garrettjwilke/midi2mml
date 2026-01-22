/*
 * MIDI to ctrmml converter (C++ port)
 * Uses craigsapp/midifile library
 */

#include <iostream>
#include <string>
#include <map>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include "../inc/midifile/include/MidiFile.h"

using namespace std;
using namespace smf;

// Constants
const char* NOTE_NAMES[] = {"c", "c+", "d", "d+", "e", "f", "f+", "g", "g+", "a", "a+", "b"};
const int PPQN = 24;
const int MEASURE_LEN = PPQN * 4;  // 96 ticks per measure

// Drum mapping
struct DrumMapping {
    int midi_pitch;
    char mml_track;
    const char* output;
};

const DrumMapping DRUM_MAP[] = {
    {36, 'F', "a"},      // Kick
    {38, 'F', "b"},      // Snare
};
const int DRUM_MAP_SIZE = sizeof(DRUM_MAP) / sizeof(DrumMapping);

// Track state for velocity/octave deduplication
struct ChannelState {
    int octave;
    int velocity;
    ChannelState() : octave(-1), velocity(-1) {}
};

// Loop information
struct LoopInfo {
    bool has_loop;      // true if L or Lx present
    bool is_infinite;   // true if L (not Lx)
    int count;          // loop count for Lx (0 if infinite)
    LoopInfo() : has_loop(false), is_infinite(false), count(0) {}
};

// Track information structure
struct TrackInfo {
    string full_name;      // "A", "A2", etc.
    char base_letter;      // 'A'-'J'
    int variation;         // 0, 2, 3, etc.
    string mml_commands;   // "@1", etc.
    LoopInfo loop_info;
    int track_index;       // MIDI track index
    string split_tracks;   // -s argument: letters to split into (e.g., "ABCD")
    bool is_split_target;  // true if created by -s split (don't process again)
    int octave_offset;     // Octave offset from track name, e.g. -1, +2

    TrackInfo() : base_letter(0), variation(0), track_index(-1), is_split_target(false), octave_offset(0) {}
};

// Utility functions
const DrumMapping* find_drum_mapping(int midi_pitch) {
    for (int i = 0; i < DRUM_MAP_SIZE; i++) {
        if (DRUM_MAP[i].midi_pitch == midi_pitch) return &DRUM_MAP[i];
    }
    return nullptr;
}

int midi_to_octave(int midi_note) {
    return midi_note / 12 - 1;
}

const char* midi_to_note(int midi_note) {
    return NOTE_NAMES[midi_note % 12];
}

int midi_to_velocity(int velocity) {
    if (velocity == 0) return 0;
    int min_vol = 5;
    int scaled = min_vol + (velocity * (15 - min_vol)) / 100;
    return min(15, scaled);
}

int vol2mdsdrv(int vol) {
    if (vol == 0) return 127;
    double result = ((-40.0 * log10((double)vol / 127.0)) / 0.75) + 0.5;
    if (result > 127) result = 127;
    return (int)result;
}

int pan2mdsdrv(int pan) {
    if (pan < 64) return 2;
    else if (pan == 64) return 3;
    else return 1;
}

void print_usage(const char* prog) {
    cerr << "Usage: " << prog << " <filename.mid>" << endl;
    cerr << endl;
    cerr << "Converts MIDI files to MML. Outputs to stdout." << endl;
    cerr << "MIDI tracks must be named with letters A-J to map to MML channels." << endl;
    cerr << endl;
    cerr << "Track name format: <letters> [commands] [L|Lx] [+/-oct]" << endl;
    cerr << "  letters  - Single letter (A) or multiple letters (ABCD, AD, BC)" << endl;
    cerr << "             Multiple letters split polyphonic notes (highest->first)" << endl;
    cerr << "  L        - Infinite loop (adds L marker)" << endl;
    cerr << "  Lx       - Loop x times (wraps notes in []x)" << endl;
    cerr << "  +/-o     - Add/subtract o from every octave command (e.g., -1, +2)" << endl;
    cerr << endl;
    cerr << "Examples:" << endl;
    cerr << "  A @1 L      - Single track A with instrument @1 and loop" << endl;
    cerr << "  ABCD @1 L   - Splits chords into A,B,C,D (highest note->A)" << endl;
    cerr << "  AD @2       - Splits into A and D only (2 notes per chord)" << endl;
    cerr << "  BC @3 -1    - Splits into B and C with octave offset -1" << endl;
}

/**
 * Main converter class for MIDI to MML conversion
 * 
 * Conversion pipeline:
 * 1. Load MIDI file and prepare for processing
 * 2. Extract tempo from MIDI file
 * 3. Parse track names (A, A2, etc.) and extract metadata (loops, commands)
 * 4. Process MIDI events (notes, program changes, control changes) into MML
 * 5. Group tracks by variation number for chunk output
 * 6. Generate formatted MML output with bar wrapping
 */
class MidiToMmlConverter {
private:
    MidiFile midifile;              // Loaded MIDI file
    double ticks_divider;            // Conversion factor: MIDI ticks -> MML ticks
    int initial_tempo;               // Tempo from MIDI file (BPM)
    
    // Track information: maps full track name (e.g., "A2") to TrackInfo
    map<string, TrackInfo> tracks;
    
    // MML timeline data: track_name -> time -> mml_string
    // Stores the MML commands/notes at each time position
    map<string, map<int, string>> mml_timelines;
    
    // State tracking for velocity/octave deduplication per track
    // Only outputs v/o when they change from previous note
    map<string, ChannelState> track_states;
    
    // Overlap detection (no polyphony allowed on same track)
    map<char, int> track_end_times;      // Base letter -> end time of last note
    map<char, int> track_last_note_num;  // Base letter -> note count for error messages
    
    /**
     * Step 1: Load and prepare MIDI file
     * - Reads MIDI file from disk
     * - Calculates time conversion factor
     * - Links note-on/note-off pairs for duration calculation
     */
    bool loadMidiFile(const string& filename) {
        if (!midifile.read(filename)) {
            cerr << "Error: Could not read MIDI file: " << filename << endl;
            return false;
        }
        
        int ticks_per_beat = midifile.getTicksPerQuarterNote();
        ticks_divider = (double)ticks_per_beat / PPQN;
        
        // Link note-ons with note-offs
        midifile.doTimeAnalysis();
        midifile.linkNotePairs();
        
        return true;
    }
    
    /**
     * Step 2: Extract tempo from MIDI file
     * Returns the first tempo event found, or 0 if none
     */
    int getTempo() {
        for (int track = 0; track < midifile.getTrackCount(); track++) {
            MidiEventList& events = midifile[track];
            for (int i = 0; i < events.size(); i++) {
                MidiEvent& event = events[i];
                if (event.isTempo()) {
                    return (int)event.getTempoBPM();
                }
            }
        }
        return 0;
    }

    /**
     * Step 3: Parse track letters and variation number from track name
     * Multi-letter names define split tracks (e.g., "ABCD" splits into A,B,C,D)
     * Returns: (letters, variation)
     * Examples: "A" -> ("A", 0), "A2" -> ("A", 2), "ABCD" -> ("ABCD", 0), "ABCD2" -> ("ABCD", 2)
     */
    pair<string, int> parseLettersAndVariation(const string& name) {
        string letters;
        int variation = 0;

        // Extract all leading uppercase letters (A-J only)
        size_t i = 0;
        while (i < name.length() && isalpha(name[i])) {
            char c = toupper(name[i]);
            if (c >= 'A' && c <= 'J') {
                letters += c;
                i++;
            } else {
                break;
            }
        }

        // Check for variation number immediately after letters
        if (i < name.length() && isdigit(name[i])) {
            size_t num_start = i;
            while (i < name.length() && isdigit(name[i])) i++;
            variation = stoi(name.substr(num_start, i - num_start));
        }

        return make_pair(letters, variation);
    }
    
    /**
     * Step 4: Extract loop information from track name
     * Handles "L" (infinite loop) and "Lx" (loop x times) markers
     */
    void extractLoopInfo(const string& name, LoopInfo& loop_info) {
        size_t loop_pos = name.rfind('L');
        if (loop_pos == string::npos) return;
        
        string after_l = name.substr(loop_pos + 1);
        
        if (after_l.empty()) {
            // Just "L" at end - infinite loop
            loop_info.has_loop = true;
            loop_info.is_infinite = true;
        } else {
            // Check if it's "Lx" where x is a number
            bool all_digits = true;
            for (char c : after_l) {
                if (!isdigit(c)) { all_digits = false; break; }
            }
            if (all_digits) {
                loop_info.has_loop = true;
                loop_info.is_infinite = false;
                loop_info.count = stoi(after_l);
            }
        }
    }
    
    /**
     * Step 5: Extract and parse all track names from MIDI file
     * Scans all tracks for track name events and parses them
     */
    void extractTrackNames() {
        for (int track = 0; track < midifile.getTrackCount(); track++) {
            MidiEventList& events = midifile[track];
            for (int i = 0; i < events.size(); i++) {
                MidiEvent& event = events[i];
                if (event.isTrackName()) {
                    string name = event.getMetaContent();
                    if (!name.empty() && isalpha(name[0])) {
                        parseTrackName(name, track);
                    }
                    break;
                }
            }
        }
        validateChannelAssignments();
    }

    /**
     * Validate that no channel letter is claimed by multiple tracks in the same variation
     * For example, "AB" and "AC" both claim channel A - this is an error
     */
    void validateChannelAssignments() {
        // Group tracks by variation, then check for duplicate channel claims
        // Map: variation -> (channel letter -> track name that claims it)
        map<int, map<char, string>> variation_channels;

        for (const auto& pair : tracks) {
            const TrackInfo& info = pair.second;
            // Skip split targets (they're created by processSplitTrack, not user-defined)
            if (info.is_split_target) continue;

            // Determine which channels this track claims
            string claimed_channels;
            if (!info.split_tracks.empty()) {
                // Split track claims all its letters
                claimed_channels = info.split_tracks;
            } else {
                // Single track claims just its base letter
                claimed_channels = string(1, info.base_letter);
            }

            // Check for conflicts
            for (char c : claimed_channels) {
                auto& channels = variation_channels[info.variation];
                if (channels.count(c)) {
                    cerr << "Error: Channel " << c;
                    if (info.variation > 0) cerr << info.variation;
                    cerr << " is claimed by multiple tracks: "
                         << channels[c] << " and " << info.full_name << endl;
                    exit(1);
                }
                channels[c] = info.full_name;
            }
        }
    }
    
    /**
     * Parse a single track name and store track information
     * Multi-letter names define split tracks (e.g., "ABCD" splits into A,B,C,D)
     * Extracts: letters (for split), variation number, MML commands, loop info, octave offset
     */
    void parseTrackName(const string& name, int track_index) {
        // Parse letters and variation
        pair<string, int> letters_var = parseLettersAndVariation(name);
        string letters = letters_var.first;
        int variation = letters_var.second;

        if (letters.empty()) {
            cerr << "Error: Track name must start with letters A-J: " << name << endl;
            exit(1);
        }

        // Multi-letter names are split tracks; single letter is normal track
        bool is_split = (letters.length() > 1);
        char base_letter = letters[0];

        // Build full name (used as key in tracks map)
        // For split tracks, use all letters (e.g., "ABCD" or "ABCD2")
        // For single tracks, use base letter (e.g., "A" or "A2")
        string full_name = letters;
        if (variation > 0) full_name += to_string(variation);

        // Check for duplicate track names
        if (tracks.count(full_name)) {
            cerr << "Error: Duplicate track name: " << full_name << endl;
            exit(1);
        }

        // Create track info
        TrackInfo info;
        info.full_name = full_name;
        info.base_letter = base_letter;
        info.variation = variation;
        info.track_index = track_index;
        if (is_split) {
            info.split_tracks = letters;
        }

        // Find where commands start (after letters and variation number)
        size_t cmd_start = letters.length();
        if (variation > 0) {
            // Skip the variation number too
            while (cmd_start < name.length() && isdigit(name[cmd_start])) cmd_start++;
        }

        // Skip leading spaces
        while (cmd_start < name.length() && name[cmd_start] == ' ') cmd_start++;

        if (cmd_start < name.length()) {
            string rest = name.substr(cmd_start);

            // Tokenize the rest of the string to find octave offsets and commands
            stringstream ss(rest);
            string token;
            string commands_and_loop = "";
            while (ss >> token) {
                if ((token[0] == '+' || token[0] == '-') && token.length() > 1) {
                    try {
                        info.octave_offset = stoi(token);
                    } catch (...) {
                        commands_and_loop += token + " ";
                    }
                } else {
                    commands_and_loop += token + " ";
                }
            }
            if (!commands_and_loop.empty()) commands_and_loop.pop_back();
            rest = commands_and_loop;

            extractLoopInfo(rest, info.loop_info);

            size_t loop_pos = rest.rfind('L');
            if (loop_pos != string::npos) {
                while (loop_pos > 0 && rest[loop_pos - 1] == ' ') loop_pos--;
                rest = rest.substr(0, loop_pos);
            }

            if (!rest.empty()) {
                info.mml_commands = rest;
            }
        }

        tracks[full_name] = info;
    }
    
    /**
     * Step 6: Convert MIDI tick time to MML tick time
     */
    int midiTimeToMmlTime(int tick) {
        return (int)(tick / ticks_divider);
    }
    
    /**
     * Step 7: Build note string with velocity/octave state tracking
     */
    string buildNoteString(const string& track_name, int midi_note, int velocity, int duration, const char* note_override = nullptr) {
        if (track_states.find(track_name) == track_states.end()) {
            track_states[track_name] = ChannelState();
        }
        ChannelState& st = track_states[track_name];
        TrackInfo& info = tracks.at(track_name);
        int octave_offset = info.octave_offset;
        int octave = midi_to_octave(midi_note) + octave_offset;
        const char* note = note_override ? note_override : midi_to_note(midi_note);
        int vel = midi_to_velocity(velocity);

        string result;
        if (vel != st.velocity) {
            st.velocity = vel;
            result += "v" + to_string(vel);
        }
        if (octave != st.octave) {
            st.octave = octave;
            result += "o" + to_string(octave);
        }
        // Add space before note if there were velocity/octave commands
        if (!result.empty()) result += " ";
        result += note;
        result += ":" + to_string(duration);
        return result;
    }

    /**
     * Step 8: Build drum note string (track F - kick/snare)
     */
    string buildDrumNoteString(const string& track_name, const DrumMapping* mapping, int velocity, int duration) {
        if (track_states.find(track_name) == track_states.end()) {
            track_states[track_name] = ChannelState();
        }
        ChannelState& st = track_states[track_name];
        int vel = midi_to_velocity(velocity);

        string result;
        if (vel != st.velocity) {
            st.velocity = vel;
            result += "v" + to_string(vel);
        }
        // Add space before note if there were velocity commands
        if (!result.empty()) result += " ";
        result += mapping->output;
        result += ":" + to_string(duration);
        return result;
    }
    
    /**
     * Step 9: Build hi-hat note string (track J)
     */
    string buildHiHatNoteString(const string& track_name, int velocity, int duration) {
        TrackInfo& info = tracks.at(track_name);
        int octave_offset = info.octave_offset;
        int forced_octave = 9 + octave_offset;
        if (track_states.find(track_name) == track_states.end()) {
            track_states[track_name] = ChannelState();
        }
        ChannelState& st = track_states[track_name];
        int vel = midi_to_velocity(velocity);
        
        string result;
        if (vel != st.velocity) {
            st.velocity = vel;
            result += "v" + to_string(vel);
        }
        if (forced_octave != st.octave) {
            st.octave = forced_octave;
            result += "o" + to_string(forced_octave);
        }
        // Add space before note if there were velocity/octave commands
        if (!result.empty()) result += " ";
        result += "a:" + to_string(duration);
        return result;
    }
    
    struct SplitNoteEvent {
        int mml_time;
        int midi_note;
        int velocity;
        int duration;
    };

    /**
     * Step 10a: Process MIDI events for a split track
     */
    void processSplitTrack(int track_index, const TrackInfo& track_info) {
        MidiEventList& events = midifile[track_index];
        const string& split_letters = track_info.split_tracks;

        for (char c : split_letters) {
            string split_name = string(1, toupper(c));
            if (track_info.variation > 0) {
                split_name += to_string(track_info.variation);
            }

            if (!tracks.count(split_name)) {
                TrackInfo split_info;
                split_info.full_name = split_name;
                split_info.base_letter = toupper(c);
                split_info.variation = track_info.variation;
                split_info.mml_commands = track_info.mml_commands;
                split_info.loop_info = track_info.loop_info;
                split_info.track_index = track_index;
                split_info.is_split_target = true;
                split_info.octave_offset = track_info.octave_offset; // Inherit offset
                tracks[split_name] = split_info;
            }
        }

        map<int, vector<SplitNoteEvent>> time_slices;

        for (int i = 0; i < events.size(); i++) {
            MidiEvent& event = events[i];
            int tick = event.tick;
            int mml_time = midiTimeToMmlTime(tick);

            if (event.isPatchChange()) {
                int program = event[1];
                for (char c : split_letters) {
                    string split_name = string(1, toupper(c));
                    if (track_info.variation > 0) split_name += to_string(track_info.variation);
                    mml_timelines[split_name][mml_time] += "@" + to_string(program);
                }
            }
            else if (event.isController()) {
                int controller = event[1];
                int value = event[2];
                for (char c : split_letters) {
                    string split_name = string(1, toupper(c));
                    if (track_info.variation > 0) split_name += to_string(track_info.variation);
                    if (controller == 7) mml_timelines[split_name][mml_time] += "V" + to_string(vol2mdsdrv(value));
                    else if (controller == 10) mml_timelines[split_name][mml_time] += "p" + to_string(pan2mdsdrv(value));
                }
            }
            else if (event.isNoteOn()) {
                if (event.getVelocity() == 0) continue;
                int end_tick = event.getTickDuration() + tick;
                int duration = midiTimeToMmlTime(end_tick) - mml_time;
                if (duration > 0) {
                    time_slices[mml_time].push_back({mml_time, event.getKeyNumber(), event.getVelocity(), duration});
                }
            }
        }

        for (auto& pair : time_slices) {
            vector<SplitNoteEvent>& notes = pair.second;
            sort(notes.begin(), notes.end(), [](const SplitNoteEvent& a, const SplitNoteEvent& b) {
                return a.midi_note > b.midi_note;
            });
            for (size_t i = 0; i < notes.size() && i < split_letters.length(); i++) {
                char target_letter = toupper(split_letters[i]);
                string split_name = string(1, target_letter);
                if (track_info.variation > 0) split_name += to_string(track_info.variation);
                const SplitNoteEvent& sne = notes[i];
                mml_timelines[split_name][sne.mml_time] +=
                    buildNoteString(split_name, sne.midi_note, sne.velocity, sne.duration);
            }
        }
    }

    /**
     * Step 10: Process MIDI events for a single track
     */
    void processTrack(int track_index, const TrackInfo& track_info) {
        if (!track_info.split_tracks.empty()) {
            processSplitTrack(track_index, track_info);
            return;
        }

        MidiEventList& events = midifile[track_index];
        int note_count = 0;
        char mml_track_id = track_info.base_letter;

        for (int i = 0; i < events.size(); i++) {
            MidiEvent& event = events[i];
            int tick = event.tick;
            int mml_time = midiTimeToMmlTime(tick);

            if (event.isPatchChange()) {
                mml_timelines[track_info.full_name][mml_time] += "@" + to_string(event[1]);
            }
            else if (event.isController()) {
                int controller = event[1];
                int value = event[2];
                if (controller == 7) mml_timelines[track_info.full_name][mml_time] += "V" + to_string(vol2mdsdrv(value));
                else if (controller == 10) mml_timelines[track_info.full_name][mml_time] += "p" + to_string(pan2mdsdrv(value));
            }
            else if (event.isNoteOn()) {
                if (event.getVelocity() == 0) continue;
                note_count++;
                int end_tick = event.getTickDuration() + tick;
                int duration = midiTimeToMmlTime(end_tick) - mml_time;

                if (duration > 0) {
                    if ((track_end_times.count(mml_track_id) && mml_time < track_end_times[mml_track_id]) ||
                        (mml_timelines[track_info.full_name].count(mml_time) && !mml_timelines[track_info.full_name][mml_time].empty())) {
                        cerr << "Error: Overlapping notes on track " << track_info.full_name
                             << " - notes #" << track_last_note_num[mml_track_id] << " and #" << note_count
                             << " (tick " << tick << ")" << endl;
                        cerr << "  To split polyphonic notes, rename track to use multiple letters" << endl;
                        cerr << "  Example: " << track_info.base_letter << "B (splits into "
                             << track_info.base_letter << " and B)" << endl;
                        exit(1);
                    }
                    track_end_times[mml_track_id] = midiTimeToMmlTime(end_tick);
                    track_last_note_num[mml_track_id] = note_count;

                    if (mml_track_id == 'J') {
                        mml_timelines[track_info.full_name][mml_time] +=
                            buildHiHatNoteString(track_info.full_name, event.getVelocity(), duration);
                    } else if (mml_track_id == 'F') {
                        const DrumMapping* mapping = find_drum_mapping(event.getKeyNumber());
                        if (mapping && mapping->mml_track == mml_track_id) {
                            mml_timelines[track_info.full_name][mml_time] +=
                                buildDrumNoteString(track_info.full_name, mapping, event.getVelocity(), duration);
                        }
                    } else {
                        mml_timelines[track_info.full_name][mml_time] +=
                            buildNoteString(track_info.full_name, event.getKeyNumber(), event.getVelocity(), duration);
                    }
                }
            }
        }
    }
    
    /**
     * Step 11: Process MIDI events for all tracks
     */
    void processMidiEvents() {
        for (auto& pair : tracks) {
            const TrackInfo& track_info = pair.second;
            if (track_info.is_split_target) continue;
            processTrack(track_info.track_index, track_info);
        }
    }
    
    /**
     * Step 12: Group tracks by variation number for chunk output
     */
    void groupTracksByVariation(map<int, vector<string>>& variation_groups) {
        for (auto& pair : tracks) {
            variation_groups[pair.second.variation].push_back(pair.first);
        }
        for (auto& pair : variation_groups) {
            sort(pair.second.begin(), pair.second.end(), [&](const string& a, const string& b) {
                return tracks[a].base_letter < tracks[b].base_letter;
            });
        }
    }
    
    /**
     * Step 13: Normalize chunk start time to 0 and calculate chunk duration
     */
    void normalizeChunkTimes(const vector<string>& track_names, int& time_offset, int& chunk_duration) {
        int chunk_start_time = -1;
        int chunk_end_time = -1;
        
        for (const string& full_name : track_names) {
            if (!mml_timelines[full_name].empty()) {
                int first_time = mml_timelines[full_name].begin()->first;
                if (chunk_start_time == -1 || first_time < chunk_start_time) {
                    chunk_start_time = first_time;
                }
                auto& timeline = mml_timelines[full_name];
                auto last_event = timeline.rbegin();
                if (last_event != timeline.rend()) {
                    int last_time = last_event->first;
                    const string& mml = last_event->second;
                    size_t colon_pos = mml.rfind(':');
                    if (colon_pos != string::npos) {
                        int duration = stoi(mml.substr(colon_pos + 1));
                        int end_time = last_time + duration;
                        if (chunk_end_time == -1 || end_time > chunk_end_time) {
                            chunk_end_time = end_time;
                        }
                    }
                }
            }
        }
        
        time_offset = (chunk_start_time == -1) ? 0 : chunk_start_time;
        chunk_duration = (chunk_end_time == -1) ? 0 : (chunk_end_time - time_offset);
        if (chunk_duration == 0) chunk_duration = 384;
    }
    
    /**
     * Step 14: Format track line with bar wrapping
     */
    string formatTrackWithBarWrapping(const TrackInfo& track_info, const map<int, string>& timeline, int time_offset, int chunk_duration) {
        string mml_line;
        mml_line += track_info.base_letter;

        if (track_info.loop_info.has_loop && track_info.loop_info.is_infinite) mml_line += " L";
        if (!track_info.mml_commands.empty()) mml_line += " " + track_info.mml_commands;
        if (track_info.loop_info.has_loop && !track_info.loop_info.is_infinite) mml_line += " [";

        if (timeline.empty()) {
            int empty_track_duration = 384;
            int current_pos = 0;
            vector<string> line_parts;
            string current_part = "";

            while (current_pos < empty_track_duration) {
                int next_bar = ((current_pos / 96) + 1) * 96;
                int rest_duration = min(next_bar, empty_track_duration) - current_pos;
                // Don't add leading space after tab (continuation line)
                if (current_part == "\t") {
                    current_part += "r:" + to_string(rest_duration);
                } else {
                    current_part += " r:" + to_string(rest_duration);
                }
                current_pos += rest_duration;
                if (current_pos % 96 == 0 && current_pos < empty_track_duration) {
                    current_part += " |";
                    line_parts.push_back(current_part);
                    current_part = "\t";
                }
            }
            if (!current_part.empty()) line_parts.push_back(current_part);
            if (!line_parts.empty()) {
                mml_line += line_parts[0];
                for (size_t i = 1; i < line_parts.size(); i++) mml_line += "\n" + line_parts[i];
            }
            if (track_info.loop_info.has_loop && !track_info.loop_info.is_infinite) mml_line += "]" + to_string(track_info.loop_info.count);
            return mml_line;
        }
        
        int current_pos = 0;
        int last_bar = 0;
        vector<string> line_parts;
        string current_part = "";
        
        for (const auto& time_pair : timeline) {
            int note_time = time_pair.first - time_offset;
            const string& mml = time_pair.second;
            if (!mml.empty()) {
                if (note_time > current_pos) {
                    // Don't add leading space after tab (continuation line)
                    if (current_part == "\t") {
                        current_part += "r:" + to_string(note_time - current_pos);
                    } else {
                        current_part += " r:" + to_string(note_time - current_pos);
                    }
                    current_pos = note_time;
                }

                // Check if we crossed a bar boundary before this note
                int note_bar = note_time / 96;
                if (note_bar > last_bar && last_bar >= 0) {
                    current_part += " |";
                    line_parts.push_back(current_part);
                    current_part = "\t";
                    last_bar = note_bar;
                }

                // Don't add leading space after tab (continuation line)
                if (current_part == "\t") {
                    current_part += mml;
                } else {
                    current_part += " " + mml;
                }

                // Update position after note
                size_t colon_pos = mml.rfind(':');
                if (colon_pos != string::npos) {
                    current_pos = note_time + stoi(mml.substr(colon_pos + 1));
                }
            }
        }

        if (!current_part.empty()) line_parts.push_back(current_part);
        if (!line_parts.empty()) {
            mml_line += line_parts[0];
            for (size_t i = 1; i < line_parts.size(); i++) mml_line += "\n" + line_parts[i];
        }
        
        if (track_info.loop_info.has_loop && current_pos > 0) {
            int track_bar_end = ((current_pos + 95) / 96) * 96;
            if (current_pos < track_bar_end) mml_line += " r:" + to_string(track_bar_end - current_pos);
        }
        if (track_info.loop_info.has_loop && !track_info.loop_info.is_infinite) mml_line += "]" + to_string(track_info.loop_info.count);
        return mml_line;
    }
    
    /**
     * Step 15: Generate final MML output
     */
    string generateOutput() {
        string output;
        if (MEASURE_LEN != 96) output += "A C" + to_string(MEASURE_LEN) + "\n";
        
        map<int, vector<string>> variation_groups;
        groupTracksByVariation(variation_groups);
        
        bool first_chunk = true;
        for (auto& var_pair : variation_groups) {
            vector<string>& track_names = var_pair.second;
            if (track_names.empty()) continue;
            if (!first_chunk) output += "\n";
            first_chunk = false;
            if (initial_tempo > 0) output += "A t" + to_string(initial_tempo) + "\n";
            
            int time_offset;
            int chunk_duration;
            normalizeChunkTimes(track_names, time_offset, chunk_duration);
            
            for (const string& full_name : track_names) {
                const TrackInfo& track_info = tracks[full_name];
                if (!isalpha(track_info.base_letter)) continue;
                // Skip split source tracks (they output via their split targets)
                if (!track_info.split_tracks.empty() && !track_info.is_split_target) continue;
                output += formatTrackWithBarWrapping(track_info, mml_timelines[full_name], time_offset, chunk_duration) + "\n";
            }
        }
        return output;
    }
    
public:
    /**
     * Main conversion entry point
     */
    bool convert(const string& filename) {
        if (!loadMidiFile(filename)) return false;
        initial_tempo = getTempo();
        extractTrackNames();
        processMidiEvents();
        return true;
    }
    
    string getOutput() {
        return generateOutput();
    }
};

/**
 * Main function - simplified entry point
 */
int main(int argc, char* argv[]) {
    if (argc < 2 || argv[1][0] == '-') {
        print_usage(argv[0]);
        return 0;
    }
    
    MidiToMmlConverter converter;
    if (!converter.convert(argv[1])) {
        return 1;
    }
    
    cout << converter.getOutput();
    return 0;
}
