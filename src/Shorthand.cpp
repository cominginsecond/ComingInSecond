// A knob recorder: one LFO, recorded by turning a knob and played back in time with a clock.
#include "house_style.hpp"
#include <atomic>


namespace shorthand {


static const int POINTS_PER_BEAT = 192;
static const int MAX_BEATS = 256;  // 64 bars of 4/4
static const int MAX_POINTS = MAX_BEATS * POINTS_PER_BEAT;
static const int BEATS_PER_BAR = 4;
static const float MAX_VOLTS = 10.f;
/** The settings of RANGE, in volts. */
static const int NUM_RANGES = 4;
static const float RANGES[NUM_RANGES] = {1.f, 2.f, 5.f, 10.f};
/** SPEED runs from /16 to x16, as a power of 2. */
static const float MAX_SPEED_OCTAVES = 4.f;
/** A reset this soon after a clock pulse belongs to that pulse, so the pulse is beat 1. Sequencers
often send both together, and one cable can arrive a sample or two late. */
static const float RESET_GRACE_SECONDS = 0.001f;
/** Turning the transport knob from STOP to REC passes through PLAY. If it gets to REC this soon, the
recording starts from where playing did. */
static const float START_GRACE_SECONDS = 1.f;

static const NVGcolor COLOR_WAVE = nvgRGB(0x8f, 0xd6, 0xc2);
static const NVGcolor COLOR_PLAY = nvgRGB(0x3d, 0xdc, 0x84);
static const NVGcolor COLOR_REC = nvgRGB(0xff, 0x40, 0x40);


/** What the snapping menus offer, in beats. */
static const std::vector<float> SNAPS = {0.25f, 0.5f, 1.f, 2.f, 4.f, 0.f};
static const std::vector<std::string> SNAP_NAMES = {"1/16 note", "1/8 note", "1/4 note", "1/2 note", "Whole note", "No snapping"};

static int snapIndex(float snap) {
	return std::find(SNAPS.begin(), SNAPS.end(), snap) - SNAPS.begin();
}

/** A saved setting, or no snapping if it isn't one of the choices. */
static float snapFromJson(json_t* j) {
	int k = snapIndex(json_number_value(j));
	return k < (int) SNAPS.size() ? SNAPS[k] : 0.f;
}

/** The first line of the grid at or after a beat. */
static double nextSnap(double beats, float snap) {
	return snap > 0.f ? std::ceil(beats / snap - 1e-9) * snap : beats;
}


/** LENGTH knob position (log2 of beats) to a length: whole beats up to 4 bars, then whole bars. */
static double knobToBeats(float x) {
	double beats = std::pow(2.0, (double) x);
	if (beats < 4 * BEATS_PER_BAR)
		return std::max(1.0, std::round(beats));
	return std::min((double) MAX_BEATS, BEATS_PER_BAR * std::round(beats / BEATS_PER_BAR));
}

static std::string beatsText(double beats) {
	int n = (int) std::round(beats);
	if (n % BEATS_PER_BAR == 0)
		return string::f(n == BEATS_PER_BAR ? "%d bar" : "%d bars", n / BEATS_PER_BAR);
	return string::f(n == 1 ? "%d beat" : "%d beats", n);
}


/** The knob position in the middle of the length that x gives. */
static float lengthDetent(float x) {
	return std::log2(knobToBeats(x));
}


struct Shorthand : Module {
	enum ParamId {
		RECORD_KNOB_PARAM,
		TRANSPORT_PARAM,
		SPEED_PARAM,
		SYNC_PARAM,
		DIR_PARAM,
		LENGTH_PARAM,
		POLARITY_PARAM,
		RANGE_PARAM,
		COUNT_IN_PARAM,
		LOOP_REC_PARAM,
		BPM_PARAM,
		DEPTH_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		AMP_INPUT,
		RESET_INPUT,
		REC_INPUT,
		CLOCK_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		LFO_OUTPUT,
		CLICK_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		PLAY_LIGHT,
		REC_LIGHT,
		LIGHTS_LEN
	};

	enum Transport { STOP, PAUSE, PLAY, REC, NUM_TRANSPORTS };
	enum Direction { FORWARD, BACKWARD, BACK_AND_FORTH, NUM_DIRECTIONS };
	enum RecordState { REC_OFF, REC_COUNT_IN, REC_ON };

	/** Volts at each point, as recorded. RANGE cuts off what is outside it, but only on the way out. */
	std::vector<float> points;

	// The settings in use, read from the knobs and switches. Some wait for a recording to finish.
	int transport = PLAY;
	bool sync = true;
	bool bipolar = true;
	int direction = FORWARD;
	int range = 2;
	bool countIn = false;
	/** How long the count-in is, 1 or 2. */
	int countInBars = 1;
	bool loopRec = false;
	int pulsesPerBeat = 1;
	/** The grid that the start of a recording snaps to, in beats, or 0. */
	float recSnap = 0.f;

	bool running = true;
	/** The speed it is playing at. When synced, a new one is taken up on the next beat. */
	float octaves = 0.f;
	/** The same as a multiple. Kept, since working it out on every sample is slow on the MetaModule. */
	double speed = 1.0;
	/** The length it is playing at, in beats. */
	double length = 16.0;
	/** Where the LENGTH knob was when that was worked out. */
	float lengthKnob = 4.f;
	/** Unsynced: beats travelled since the last reset. */
	double travelled = 0.0;
	/** Synced: the master beat at which the LFO was at its start. */
	double origin = 0.0;
	/** Where it is reading, in beats, for the screen. */
	double position = 0.0;

	// Where the last start was from, and how long ago.
	float sinceStart = 1e6f;
	double startMaster = 0.0;
	double startDistance = 0.0;

	// Highest excursion from zero, for amplitude CV above 0 V. Measured a few points per sample.
	float peak = 0.f;
	float scanPeak = 0.f;
	int scanIndex = 0;
	bool scanning = true;
	/** What DEPTH and the amplitude CV are multiplying the shape by, also for the screen. */
	float gain = 1.f;

	// The master beat counter, from CLOCK or the BPM knob.
	double master = 0.0;
	int64_t pulse = 0;           // the last clock pulse reached
	bool awaitPulse = false;     // hold until the next pulse, which is number `pulse`
	bool wasClocked = false;
	bool pulseSeen = false;
	float sincePulse = 1.f;
	float pulsePeriod = 0.5f;
	bool oddGap = false;

	// Recording.
	RecordState recState = REC_OFF;
	double recStart = 0.0;     // master beat where recording begins
	bool counting = false;     // whether there is a count-in before it
	int countBeats = BEATS_PER_BAR;  // and how long it is
	double countFrom = 0.0;    // master beat where the count starts
	double recPos = 0.0;       // beats recorded
	double recBeats = 0.0;     // beats to record: once round
	int64_t recPointsLeft = 0;
	bool recFirst = false;     // the first point is still to be written
	double recDistance = 0.0;  // beats travelled at the last point written
	float recValue = 0.5f;     // smoothed record knob
	float recLast = 0.5f;
	/** Master beats between which the play head is paused, for the count-in. */
	double holdFrom = 0.0, holdUntil = 0.0;

	/** The last recording can be undone from the menu. Each point it covers is marked with the
	recording's number, and what was there before is kept, so that starting one costs nothing. */
	std::vector<float> replaced;
	std::vector<uint32_t> marks;
	std::atomic<uint32_t> take{1};
	std::atomic<bool> haveTake{false};
	std::atomic<bool> takeUndone{false};
	/** Whether that was a standard shape, which is undone in the same way. */
	std::atomic<bool> takeIsShape{false};
	/** A standard shape can also change LENGTH and SPEED. */
	struct Knobs {
		float length, speed;
	};
	/** Where they go when it is undone, or done again. */
	Knobs otherKnobs = {0.f, 0.f};
	bool shapeMovedLength = false;
	bool shapeMovedSpeed = false;

	// Count-in click.
	int64_t lastClickBeat = -1;
	float clickTime = 1.f;
	bool clickAccent = false;

	dsp::SchmittTrigger clockTrigger, resetTrigger, recTrigger;
	dsp::ClockDivider settingsDivider;

	struct SpeedQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			Shorthand* m = static_cast<Shorthand*>(module);
			return m ? m->speedText() : "";
		}
		/** Accepts 2, x2, 0.5 and /2. */
		void setDisplayValueString(std::string s) override {
			bool divide = s.find('/') != std::string::npos;
			size_t digits = s.find_first_of("0123456789.");
			float v = digits == std::string::npos ? 0.f : std::atof(s.c_str() + digits);
			if (v > 0.f)
				setValue(divide ? -std::log2(v) : std::log2(v));
		}
	};
	struct LengthQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			return beatsText(knobToBeats(getValue()));
		}
		/** Accepts "3 beats"; a plain number is bars. */
		void setDisplayValueString(std::string s) override {
			float v = std::atof(s.c_str());
			if (s.find("beat") == std::string::npos)
				v *= BEATS_PER_BAR;
			if (v > 0.f)
				setValue(std::log2(v));
		}
	};

	struct BpmQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			Shorthand* m = static_cast<Shorthand*>(module);
			return m ? string::f("%g", m->bpm()) : "";
		}
	};

	Shorthand() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		points.assign(MAX_POINTS, 0.f);
		replaced.assign(MAX_POINTS, 0.f);
		marks.assign(MAX_POINTS, 0);
		configParam(RECORD_KNOB_PARAM, 0.f, 1.f, 0.5f, "Record knob", "%", 0.f, 100.f)->randomizeEnabled = false;
		configSwitch(TRANSPORT_PARAM, 0.f, NUM_TRANSPORTS - 1, PLAY, "Transport", {"Stop", "Pause", "Play", "Record"})->randomizeEnabled = false;
		configParam<SpeedQuantity>(SPEED_PARAM, -MAX_SPEED_OCTAVES, MAX_SPEED_OCTAVES, 0.f, "Speed");
		configSwitch(SYNC_PARAM, 0.f, 1.f, 1.f, "Sync to the clock", {"Off", "On"});
		configSwitch(DIR_PARAM, 0.f, NUM_DIRECTIONS - 1, 0.f, "Direction", {"Forward", "Backward", "Back and forth"});
		configParam<LengthQuantity>(LENGTH_PARAM, 0.f, 8.f, 4.f, "Length");
		configSwitch(POLARITY_PARAM, 0.f, 1.f, 1.f, "Polarity", {"Unipolar", "Bipolar"});
		configSwitch(RANGE_PARAM, 0.f, NUM_RANGES - 1, 2.f, "Range", {"1 V", "2 V", "5 V", "10 V"});
		configSwitch(COUNT_IN_PARAM, 0.f, 1.f, 0.f, "Count-in before recording", {"Off", "On"})->randomizeEnabled = false;
		configSwitch(LOOP_REC_PARAM, 0.f, 1.f, 0.f, "Keep recording round the loop", {"Off", "On"})->randomizeEnabled = false;
		configParam<BpmQuantity>(BPM_PARAM, 30.f, 300.f, 120.f, "Tempo without a clock", " BPM")->randomizeEnabled = false;
		configParam(DEPTH_PARAM, 0.f, 1.f, 1.f, "Depth", "%", 0.f, 100.f)->smoothEnabled = true;
		configInput(AMP_INPUT, "Amplitude CV (-10 V none, 0 V as set by DEPTH, +10 V full range)");
		configInput(RESET_INPUT, "Reset trigger");
		configInput(REC_INPUT, "Record trigger (starts a recording, or ends one)");
		configInput(CLOCK_INPUT, "Clock");
		configOutput(LFO_OUTPUT, "LFO");
		configOutput(CLICK_OUTPUT, "Count-in click");
		settingsDivider.setDivision(32);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		pulsesPerBeat = 1;
		recSnap = 0.f;
		countInBars = 1;
		setPoints(std::vector<float>(MAX_POINTS, 0.f));
		loadSettings();
		restart();
	}

	// ---- Settings -------------------------------------------------------------------------------

	/** Which step a switch or stepped knob is at. It has to move clearly past halfway to change, so
	that a hardware knob resting between two steps doesn't flicker. */
	int readStep(int param, int current) {
		float v = params[param].getValue();
		return std::fabs(v - current) > 0.6f ? (int) std::round(v) : current;
	}

	/** Takes up every setting as it is, without acting on the changes. */
	void loadSettings() {
		transport = (int) std::round(params[TRANSPORT_PARAM].getValue());
		running = transport >= PLAY;
		sinceStart = 1e6f;
		sync = params[SYNC_PARAM].getValue() > 0.5f;
		bipolar = params[POLARITY_PARAM].getValue() > 0.5f;
		direction = (int) std::round(params[DIR_PARAM].getValue());
		range = (int) std::round(params[RANGE_PARAM].getValue());
		countIn = params[COUNT_IN_PARAM].getValue() > 0.5f;
		loopRec = params[LOOP_REC_PARAM].getValue() > 0.5f;
		setOctaves(knobOctaves());
		lengthKnob = params[LENGTH_PARAM].getValue();
		length = knobToBeats(lengthKnob);
		remeasure();
	}

	/** The speed set by the knob, as a power of 2. When synced it moves in whole steps: /16, /8 ... x16. */
	float knobOctaves() {
		float x = params[SPEED_PARAM].getValue();
		return sync ? std::round(x) : x;
	}

	/** SPEED clicks from one speed to the next, but only when synced. */
	float speedDetent(float x) const {
		return sync ? std::round(x) : x;
	}

	/** The tempo without a clock. The MetaModule's knobs have no detents, so there it is rounded here. */
	float bpm() {
		float x = params[BPM_PARAM].getValue();
#if defined METAMODULE || defined SHORTHAND_LIKE_METAMODULE
		x = std::round(x);
#endif
		return x;
	}

	/** What a knob is taken to be set to: the nearest stop, if it has them. */
	float detented(int param, float x) const {
		switch (param) {
			case SPEED_PARAM: return speedDetent(x);
			case LENGTH_PARAM: return lengthDetent(x);
			case BPM_PARAM: return std::round(x);
			default: return x;
		}
	}

#ifdef METAMODULE
	/** Where the MetaModule draws a knob, 0 to 1, so that it jumps from stop to stop. The value itself is
	left alone: a patch sets SPEED before SYNC, so it isn't known yet whether SPEED has stops. */
	float get_param(int id) const override {
		if (id != SPEED_PARAM && id != LENGTH_PARAM && id != BPM_PARAM)
			return Module::get_param(id);
		const ParamQuantity* q = paramQuantities[id];
		return (detented(id, params[id].getValue()) - q->minValue) / (q->maxValue - q->minValue);
	}
#endif

	void setOctaves(float x) {
		octaves = x;
		speed = std::exp2((double) x);
	}

	std::string speedText() {
		float x = knobOctaves();
		if (sync)
			return x < 0.f ? string::f("/%d", 1 << (int) -x) : string::f("x%d", 1 << (int) x);
		return string::f("x%.2f", std::pow(2.f, x));
	}

	/** Transport keys pressed since the settings were last read. Set by the panel, in VCV Rack only. */
	enum TransportKey { KEY_NONE = 0, KEY_PLAY = 1, KEY_STOP = 2, KEY_REC = 4 };
	std::atomic<int> keysPressed{0};

	/** Does what turning the transport knob would, and turns it to match. The knob may already point
	there: it stays at REC after a recording ends, and the REC jack doesn't move it. */
	void processKeys() {
		int keys = keysPressed.exchange(0);
		if (keys == 0)
			return;
		int to;
		if (keys & KEY_STOP)
			to = STOP;
		else if (keys & KEY_REC)
			to = recState == REC_OFF ? REC : PLAY;
		else
			to = running ? PAUSE : PLAY;
		params[TRANSPORT_PARAM].setValue(to);
		// This wasn't the knob passing through PLAY on its way to REC.
		sinceStart = 1e6f;
		moveTransport(to);
	}

	void readSettings() {
		processKeys();
		int to = readStep(TRANSPORT_PARAM, transport);
		if (to != transport)
			moveTransport(to);
		countIn = readStep(COUNT_IN_PARAM, countIn);
		loopRec = readStep(LOOP_REC_PARAM, loopRec);
		if (recState != REC_ON) {
			bool newSync = readStep(SYNC_PARAM, sync);
			if (newSync != sync) {
				// Leaving the clock carries on from the same place; joining it lines up with beat 1.
				travelled = distance();
				origin = 0.0;
				sync = newSync;
				setOctaves(knobOctaves());
			}
			int newDirection = readStep(DIR_PARAM, direction);
			if (newDirection != direction) {
				// Turn round on the spot, from wherever the play head is.
				double p = foldPosition(distance(), length, direction);
				direction = newDirection;
				setDistance(direction == BACKWARD ? length - p : p);
			}
			bool newBipolar = readStep(POLARITY_PARAM, bipolar);
			int newRange = readStep(RANGE_PARAM, range);
			if (newBipolar != bipolar || newRange != range) {
				bipolar = newBipolar;
				range = newRange;
				remeasure();
			}
		}
		lights[PLAY_LIGHT].setBrightness(running && recState == REC_OFF ? 1.f : 0.f);
		lights[REC_LIGHT].setBrightness(recState != REC_OFF ? 1.f : 0.f);
	}

	// ---- Volts ----------------------------------------------------------------------------------

	/** How far volts are from zero, as a fraction of the range: -1..1 when bipolar, 0..1 when unipolar.
	Anything outside the range is cut off. */
	float voltsToExcursion(float volts) {
		return clamp(volts / RANGES[range], bipolar ? -1.f : 0.f, 1.f);
	}

	/** Heights are places on the screen, 0 (bottom) to 1 (top). */
	float heightToVolts(float height) {
		return RANGES[range] * (bipolar ? 2.f * height - 1.f : height);
	}

	float voltsToHeight(float volts, float gain = 1.f) {
		float x = clamp(voltsToExcursion(volts) * gain, -1.f, 1.f);
		return bipolar ? 0.5f + 0.5f * x : x;
	}

	void remeasure() {
		scanning = true;
		scanIndex = 0;
		scanPeak = 0.f;
	}

	int countOf(double beats) {
		return clamp((int) std::ceil(beats * POINTS_PER_BEAT - 1e-6), 1, MAX_POINTS);
	}

	void measurePeak() {
		if (!scanning)
			return;
		int count = countOf(length);
		int end = std::min(scanIndex + 16, count);
		for (int k = scanIndex; k < end; k++)
			scanPeak = std::max(scanPeak, std::fabs(voltsToExcursion(points[k])));
		scanIndex = end;
		if (end >= count) {
			peak = scanPeak;
			scanning = false;
		}
	}

	/** DEPTH sets the size of the shape. From there, amplitude CV of -10 V flattens it, 0 V leaves it, and
	+10 V grows it until its peak fills the range. */
	float amplitudeGain() {
		float depth = params[DEPTH_PARAM].getValue();
		if (!inputs[AMP_INPUT].isConnected())
			return depth;
		float cv = clamp(inputs[AMP_INPUT].getVoltage() / 10.f, -1.f, 1.f);
		if (cv <= 0.f)
			return depth * (1.f + cv);
		return peak < 1e-4f ? depth : crossfade(depth, 1.f / peak, cv);
	}

	float voltsAt(double beats) {
		double x = beats * POINTS_PER_BEAT;
		int count = countOf(length);
		int a = clamp((int) x, 0, count - 1);
		// The last point leads back to the first, except when bouncing off the end.
		int b = a + 1 < count ? a + 1 : (direction == BACK_AND_FORTH ? a : 0);
		return crossfade(points[a], points[b], clamp((float) (x - a), 0.f, 1.f));
	}

	// ---- Position in time -----------------------------------------------------------------------

	/** Beats travelled since the start. */
	double distance() {
		return sync ? (master - origin) * speed : travelled;
	}

	void setDistance(double d) {
		travelled = d;
		origin = master - d / speed;
	}

	/** Where a distance travelled lands, for the direction. */
	static double foldPosition(double travelled, double length, int direction) {
		double span = direction == BACK_AND_FORTH ? 2.0 * length : length;
		double p = travelled - span * std::floor(travelled / span);
		if (direction == BACKWARD)
			return length - p;
		if (direction == BACK_AND_FORTH && p > length)
			return span - p;
		return p;
	}

	/** Takes up a new speed without moving the play head. When synced it waits for the next beat, to stay
	in time with the clock. before is the master beat one sample ago. */
	void followSpeedKnob(double before) {
		float x = knobOctaves();
		if (x == octaves)
			return;
		if (sync) {
			double beat = std::ceil(before - 1e-9);
			if (beat > master + 1e-9)
				return;
			origin = beat - (beat - origin) * std::exp2((double) octaves - x);
		}
		setOctaves(x);
	}

	/** Takes up a new length without moving the play head, if it still fits. Otherwise it wraps round. */
	void followLength() {
		float knob = params[LENGTH_PARAM].getValue();
		if (knob == lengthKnob)
			return;
		lengthKnob = knob;
		double old = length;
		double beats = knobToBeats(knob);
		if (beats == old)
			return;
		length = beats;
		remeasure();
		if (recState == REC_ON) {
			// Still once round, at the new length.
			recBeats *= length / old;
			recPointsLeft = std::max((int64_t) std::ceil((recBeats - recPos) * POINTS_PER_BEAT - 1e-6), (int64_t) 0);
		}
		double d = distance();
		// Waiting at the start, it stays there, which is the end of the shape when backward.
		if (d == 0.0)
			return;
		double p = foldPosition(d, old, direction);
		if (p > length)
			p = std::fmod(p, length);
		double moved = p;
		if (direction == BACKWARD)
			moved = length - p;
		else if (direction == BACK_AND_FORTH && foldPosition(d, 2.0 * old, FORWARD) > old)
			moved = 2.0 * length - p;
		setDistance(moved);
	}

	void restart() {
		master = 0.0;
		pulse = 0;
		// With a clock, hold beat 1 until its pulse arrives, unless it only just did.
		awaitPulse = wasClocked && !(pulseSeen && sincePulse < RESET_GRACE_SECONDS);
		origin = travelled = 0.0;
		setOctaves(knobOctaves());
		recStart = holdFrom = holdUntil = countFrom = 0.0;
		if (recState == REC_COUNT_IN)
			recStart = holdUntil = counting ? countBeats : 0.0;
		else if (recState == REC_ON)
			startPass(0.0);
		sinceStart = 1e6f;
		lastClickBeat = -1;
	}

	void holdForPulse() {
		if (!wasClocked)
			return;
		pulse = (int64_t) std::ceil(master * pulsesPerBeat - 1e-9);
		awaitPulse = true;
	}

	void setPulsesPerBeat(int n) {
		pulsePeriod *= (float) pulsesPerBeat / n;
		pulsesPerBeat = n;
		pulseSeen = false;
		oddGap = false;
		holdForPulse();
	}

	void advanceMaster(float dt, bool clocked) {
		// Checked even when unpatched, so a clock patched in mid-pulse counts from that pulse.
		bool clockPulse = clockTrigger.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 1.f);
		if (clocked != wasClocked) {
			wasClocked = clocked;
			awaitPulse = false;
			pulseSeen = false;
			oddGap = false;
			pulsePeriod = 60.f / bpm() / pulsesPerBeat;
			holdForPulse();
		}
		if (!clocked) {
			if (running)
				master += dt * bpm() / 60.0;
			return;
		}

		sincePulse += dt;
		if (clockPulse) {
			if (pulseSeen) {
				// One long gap is a clock that stopped and restarted; two in a row is a slower tempo.
				bool odd = sincePulse > 2.5f * pulsePeriod;
				if (!odd || oddGap)
					pulsePeriod = sincePulse;
				oddGap = odd && !oddGap;
			}
			pulseSeen = true;
			sincePulse = 0.f;
			if (running) {
				if (awaitPulse)
					awaitPulse = false;
				else
					pulse++;
				master = std::max(master, (double) pulse / pulsesPerBeat);
			}
		}
		else if (running && !awaitPulse) {
			// Glide towards the next pulse and wait there if it is late.
			double next = (double) (pulse + 1) / pulsesPerBeat;
			master = std::min(master + dt / (pulsePeriod * pulsesPerBeat), std::max(master, next));
		}
	}

	// ---- Transport ------------------------------------------------------------------------------

	void start() {
		if (running)
			return;
		startMaster = master;
		startDistance = distance();
		sinceStart = 0.f;
		running = true;
		holdForPulse();
	}

	/** Ends a recording, or calls off its count-in. */
	void endRecording() {
		if (recState == REC_ON)
			finishRecording();
		else if (recState == REC_COUNT_IN)
			cancelCountIn();
	}

	void moveTransport(int to) {
		transport = to;
		if (to == REC) {
			if (recState == REC_OFF)
				startRecording(true);
			return;
		}
		endRecording();
		if (to == PLAY) {
			start();
			return;
		}
		running = false;
		if (to == STOP)
			restart();
	}

	// ---- Recording ------------------------------------------------------------------------------

	bool held() {
		// Without sync, it mustn't set off before the pulse that recording starts on.
		if (recState == REC_COUNT_IN && awaitPulse)
			return true;
		return master >= holdFrom - 1e-9 && master < holdUntil - 1e-9;
	}

	/** Keeps a paused, synced play head where it is while the master beat moves on. */
	void holdPlayHead(double before) {
		double from = std::max(before, holdFrom), until = std::min(master, holdUntil);
		if (until > from && sync)
			origin += until - from;
	}

	/** Lets a paused play head go when there will be no recording. When synced it waits for the beat. */
	void cancelCountIn() {
		recState = REC_OFF;
		holdUntil = sync ? std::min(holdUntil, std::ceil(master - 1e-9)) : 0.0;
	}

	void startRecording(bool withKnob) {
		bool justStarted = withKnob && running && sinceStart < START_GRACE_SECONDS;
		bool playing = running && !awaitPulse && !justStarted;
		if (justStarted) {
			// On its way from STOP to REC the knob set off playing. Go back to where that was.
			if (!wasClocked)
				master = startMaster;
			setDistance(startDistance);
		}
		start();
		double now = awaitPulse ? (double) pulse / pulsesPerBeat : master;
		// Set back to where it was while the clock ran on: it has to wait there.
		bool pinned = justStarted && wasClocked;
		counting = countIn;
		countBeats = countInBars * BEATS_PER_BAR;
		// The play head waits through the count, which is whole bars, so that it is still in time afterwards.
		if (counting && recSnap > 0.f) {
			// It plays on to the next line of the grid, and the count starts there.
			countFrom = nextSnap(now, recSnap);
			recStart = countFrom + countBeats;
			holdFrom = pinned ? master : countFrom;
		}
		else if (counting) {
			// The count starts at once, from the nearest beat. From a standstill, that is wherever it stands.
			double beat = playing || pinned ? std::round(now) : now;
			countFrom = master;
			recStart = beat + countBeats;
			if (playing && sync && beat < master)
				origin += master - beat;
			holdFrom = playing && sync ? std::max(beat, master) : master;
		}
		else {
			recStart = nextSnap(pinned ? std::ceil(now - 1e-9) : now, recSnap);
			holdFrom = recSnap > 0.f && !pinned ? recStart : master;
		}
		holdUntil = recStart;
		sinceStart = 1e6f;
		// Joining the count partway through a beat, leave out that beat's click. It would be off the beat.
		lastClickBeat = -1;
		double left = std::ceil(recStart - master - 1e-9);
		if (counting && !awaitPulse && left - (recStart - master) > 0.1)
			lastClickBeat = countBeats - (int64_t) left;
		recState = REC_COUNT_IN;
	}

	/** Sets out to record once round, starting after d beats travelled. */
	void startPass(double d) {
		recBeats = length;
		if (direction == BACK_AND_FORTH) {
			// From partway along: to the end it is heading for, then the whole way back.
			double toEnd = length - std::fmod(foldPosition(d, 2.0 * length, FORWARD), length);
			if (toEnd > 1e-6 && toEnd < length - 1e-6)
				recBeats += toEnd;
		}
		recPos = 0.0;
		recPointsLeft = (int64_t) std::ceil(recBeats * POINTS_PER_BEAT - 1e-6);
		recDistance = d;
		recFirst = true;
	}

	void beginRecording() {
		recState = REC_ON;
		take++;
		takeUndone = false;
		takeIsShape = false;
		haveTake = true;
		recValue = recLast = params[RECORD_KNOB_PARAM].getValue();
		// The sample that reaches recStart has already gone a little past it.
		startPass(sync ? (recStart - origin) * speed : travelled);
	}

	void writePoint(int k, float volts) {
		if (marks[k] != take) {
			replaced[k] = points[k];
			marks[k] = take;
		}
		points[k] = volts;
	}

	/** Records under the play head as it travels. step is how far it has just moved. */
	void writePoints(double step) {
		double d = distance();
		if (std::fabs(recDistance - (d - step)) > 0.01) {
			// A new length moved the play head.
			recDistance = d - step;
			recFirst = true;
		}
		int64_t from = (int64_t) std::floor(recDistance * POINTS_PER_BEAT + 1e-6);
		if (recFirst)
			from = (int64_t) std::ceil(recDistance * POINTS_PER_BEAT - 1e-6) - 1;
		int64_t to = (int64_t) std::floor(d * POINTS_PER_BEAT + 1e-6);
		int count = countOf(length);
		for (int64_t n = from + 1; n <= to && (loopRec || recPointsLeft > 0); n++) {
			double p = foldPosition((double) n / POINTS_PER_BEAT, length, direction);
			int k = std::max((int) std::floor(p * POINTS_PER_BEAT + 1e-6), 0);
			if (k >= count)
				k = direction == BACK_AND_FORTH ? count - 1 : 0;
			writePoint(k, heightToVolts(crossfade(recLast, recValue, float(n - from) / (to - from))));
			recPointsLeft--;
			recFirst = false;
		}
		if (to > from)
			recLast = recValue;
		recDistance = d;
		recPos += step;
		if (recPos >= recBeats - 1e-9 && !loopRec)
			finishRecording();
	}

	/** It was playing all along, so it just carries on. */
	void finishRecording() {
		recState = REC_OFF;
		remeasure();
	}

	void processRecording(float dt) {
		if (recState == REC_COUNT_IN && running && !awaitPulse && master >= recStart - 1e-9)
			beginRecording();
		// Knob moves arrive in steps from the screen; round them off a little.
		if (recState == REC_ON)
			recValue += (params[RECORD_KNOB_PARAM].getValue() - recValue) * std::min(1.f, dt / 0.008f);
	}

	/** Puts back what the last recording replaced, or, if that has been done, the recording. */
	void toggleTake() {
		if (!haveTake)
			return;
		endRecording();
		for (int k = 0; k < MAX_POINTS; k++)
			if (marks[k] == take)
				std::swap(points[k], replaced[k]);
		if (takeIsShape) {
			Knobs now = knobs();
			setKnobs({shapeMovedLength ? otherKnobs.length : now.length, shapeMovedSpeed ? otherKnobs.speed : now.speed});
			otherKnobs = now;
		}
		takeUndone = !takeUndone;
		remeasure();
	}

	/** Replaces the whole shape. The last recording can't be undone from the menu after this. */
	void setPoints(const std::vector<float>& v) {
		endRecording();
		haveTake = false;
		take++;
		std::copy(v.begin(), v.end(), points.begin());
		remeasure();
	}

	enum StandardShape { SINE, TRIANGLE, SAW, SQUARE, NUM_STANDARD_SHAPES };

	/** Height of a standard shape at point k of a cycle of n points, 0 to 1. */
	static float standardHeight(int shape, int k, int n) {
		float p = (float) k / n;
		switch (shape) {
			case SINE: return 0.5f + 0.5f * std::sin(2.f * float(M_PI) * p);
			case TRIANGLE: return p < 0.25f ? 0.5f + 2.f * p : p < 0.75f ? 1.5f - 2.f * p : 2.f * p - 1.5f;
			// The last point is the far end of the ramp, so that it covers the whole range.
			case SAW: return (float) k / (n - 1);
			default: return p < 0.5f ? 1.f : 0.f;
		}
	}

	Knobs knobs() {
		return {params[LENGTH_PARAM].getValue(), params[SPEED_PARAM].getValue()};
	}

	void setKnobs(const Knobs& k) {
		params[LENGTH_PARAM].setValue(k.length);
		params[SPEED_PARAM].setValue(k.speed);
	}

	/** Replaces the recording with a standard shape that fills RANGE, one cycle every so many beats.
	LENGTH grows if the cycles don't fit evenly, and SPEED goes to x1. Undone like a recording. */
	void setStandardShape(int shape, double cycleBeats) {
		endRecording();
		otherKnobs = knobs();
		double old = knobToBeats(otherKnobs.length);
		double beats = std::min(std::ceil(old / cycleBeats - 1e-6) * cycleBeats, (double) MAX_BEATS);
		shapeMovedLength = beats != old;
		shapeMovedSpeed = otherKnobs.speed != 0.f;
		setKnobs({shapeMovedLength ? (float) std::log2(beats) : otherKnobs.length, 0.f});
		replaced = points;
		take++;
		std::fill(marks.begin(), marks.end(), take.load());
		int n = countOf(cycleBeats);
		for (int k = 0; k < MAX_POINTS; k++)
			points[k] = k < n ? heightToVolts(standardHeight(shape, k, n)) : points[k - n];
		takeUndone = false;
		takeIsShape = true;
		haveTake = true;
		remeasure();
	}

	/** The shape as it was before the last recording. */
	std::vector<float> beforeTake() {
		std::vector<float> v = points;
		for (int k = 0; k < MAX_POINTS; k++)
			if (marks[k] == take)
				v[k] = replaced[k];
		return v;
	}

	/** Whether it can't start until a clock that isn't running does. */
	bool waitingForClock() {
		return awaitPulse && !(pulseSeen && sincePulse < 2.5f * pulsePeriod);
	}

	/** Whether it is still playing on to the line of the grid where the count starts. */
	bool beforeCount() {
		return counting && master < countFrom - 1e-9;
	}

	/** The count to show before recording starts, 1 to 4 and round again. */
	int countInNumber() {
		int left = clamp((int) std::ceil(countInLeft() - 1e-9), 1, countBeats);
		return (countBeats - left) % BEATS_PER_BAR + 1;
	}

	/** Beats left before recording starts, or 0. */
	double countInLeft() {
		return recState == REC_COUNT_IN ? std::max(0.0, recStart - master) : 0.0;
	}

	float processClick(float dt) {
		if (recState == REC_COUNT_IN && running && !awaitPulse) {
			// Beat number within the count-in, from 0. Before it starts this is negative.
			int64_t beat = countBeats - (int64_t) std::ceil(recStart - master - 1e-9);
			if (counting && beat >= 0 && beat < countBeats && beat != lastClickBeat) {
				lastClickBeat = beat;
				clickTime = 0.f;
				clickAccent = beat % BEATS_PER_BAR == 0;
			}
		}
		if (clickTime >= 0.05f)
			return 0.f;
		float v = 5.f * std::sin(2.f * float(M_PI) * (clickAccent ? 1600.f : 1000.f) * clickTime) * (1.f - clickTime / 0.05f);
		clickTime += dt;
		return v;
	}

	// ---- Audio ----------------------------------------------------------------------------------

	void process(const ProcessArgs& args) override {
		float dt = args.sampleTime;
		if (settingsDivider.process())
			readSettings();
		if (recTrigger.process(inputs[REC_INPUT].getVoltage(), 0.1f, 1.f)) {
			if (recState == REC_OFF)
				startRecording(false);
			else
				endRecording();
		}
		if (resetTrigger.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 1.f))
			restart();
		if (running && sinceStart < START_GRACE_SECONDS)
			sinceStart += dt;

		double before = master;
		advanceMaster(dt, inputs[CLOCK_INPUT].isConnected());
		holdPlayHead(before);
		processRecording(dt);
		outputs[CLICK_OUTPUT].setVoltage(processClick(dt));

		followSpeedKnob(before);
		double freeStep = dt * bpm() / 60.0 * speed;
		bool moving = running && !held();
		if (moving && !sync)
			travelled += freeStep;
		followLength();
		float volts;
		if (recState == REC_ON) {
			if (running)
				writePoints(sync ? (master - std::max(before, recStart)) * speed : freeStep);
		}
		position = foldPosition(distance(), length, direction);
		// Not the same test as above, since the recording may just have ended.
		if (recState == REC_ON) {
			volts = heightToVolts(recValue);
		}
		else {
			measurePeak();
			volts = voltsAt(position);
		}
		gain = amplitudeGain();
		float x = clamp(voltsToExcursion(volts) * gain, -1.f, 1.f);
		// Pausing holds the voltage, but stopping lets go of it.
		bool stopped = !running && transport == STOP;
		outputs[LFO_OUTPUT].setVoltage(stopped ? 0.f : x * RANGES[range]);
	}

	// ---- Saving ---------------------------------------------------------------------------------

	/** Voltages are 16-bit, -10 to 10 V, base64-encoded, up to the last one that isn't 0 V. */
	json_t* dataToJson() override {
		int count = MAX_POINTS;
		while (count > 0 && points[count - 1] == 0.f)
			count--;
		std::vector<uint8_t> bytes(count * 2);
		for (int k = 0; k < count; k++) {
			// 65534 is even, so 0 V is stored exactly.
			int v = (int) std::round(clamp(points[k] / MAX_VOLTS, -1.f, 1.f) * 32767.f) + 32767;
			bytes[2 * k] = v & 0xff;
			bytes[2 * k + 1] = v >> 8;
		}
		json_t* root = json_object();
		json_object_set_new(root, "pointsPerBeat", json_integer(POINTS_PER_BEAT));
		json_object_set_new(root, "volts", json_string(string::toBase64(bytes).c_str()));
		json_object_set_new(root, "pulsesPerBeat", json_integer(pulsesPerBeat));
		json_object_set_new(root, "countInBars", json_integer(countInBars));
		json_object_set_new(root, "recSnap", json_real(recSnap));
		return root;
	}

	void dataFromJson(json_t* root) override {
		recState = REC_OFF;
		json_t* voltsJ = json_object_get(root, "volts");
		if (json_is_string(voltsJ) && json_integer_value(json_object_get(root, "pointsPerBeat")) == POINTS_PER_BEAT) {
			try {
				std::vector<uint8_t> bytes = string::fromBase64(json_string_value(voltsJ));
				std::vector<float> v(MAX_POINTS, 0.f);
				int count = std::min((int) bytes.size() / 2, MAX_POINTS);
				for (int k = 0; k < count; k++)
					v[k] = (std::min(bytes[2 * k] | (bytes[2 * k + 1] << 8), 65534) - 32767) / 32767.f * MAX_VOLTS;
				setPoints(v);
			}
			catch (std::exception& e) {
				WARN("Shorthand: couldn't read the recording in this patch");
			}
		}
		if (json_t* j = json_object_get(root, "pulsesPerBeat"))
			pulsesPerBeat = clamp((int) json_integer_value(j), 1, 96);
		countInBars = json_integer_value(json_object_get(root, "countInBars")) == 2 ? 2 : 1;
		recSnap = snapFromJson(json_object_get(root, "recSnap"));
		// Params load first, so the knobs are already where they were saved. One left at REC plays.
		loadSettings();
		restart();
	}
};


// ---- Panel --------------------------------------------------------------------------------------

#if defined METAMODULE || defined SHORTHAND_LIKE_METAMODULE
/** On the MetaModule's small screen, lines have to be thicker, and fewer points will do. Faint lines
are plain dark ones, and changes of state are shown in large text. */
static const bool SMALL_SCREEN = true;
#else
static const bool SMALL_SCREEN = false;
#endif


/** A letter as lines on a grid 4 wide and 6 high, from the top left. Each pair of digits is a point,
and a space starts a new line. */
static const char* letterLines(char c) {
	switch (c) {
		case '0': case 'O': return "103041453616050110";
		case '1': return "112026";
		case '2': return "01103041420646";
		case '3': return "0110304142334445361605 1333";
		case '4': return "36300444";
		case '5': return "4000023243453606";
		case '6': return "30100105163645443303";
		case '7': return "004016";
		case '8': return "103041423313020110 1304051636454433";
		case '9': return "43130201103041453616";
		case 'A': return "062046 1434";
		case 'B': return "06003041423303 3344453606";
		case 'C': return "4130100105163645";
		case 'D': return "00204244260600";
		case 'E': return "40000646 0333";
		case 'F': return "400006 0333";
		case 'G': return "41301001051636454323";
		case 'I': return "0006";
		case 'K': return "0006 4004 1346";
		case 'L': return "000646";
		case 'N': return "06004640";
		case 'P': return "06003041423303";
		case 'R': return "06003041423303 2346";
		case 'S': return "413010010213334445361605";
		case 'T': return "0040 2026";
		case 'U': return "000516364540";
		case 'W': return "0016223640";
		case 'Y': return "002340 2326";
		case 'x': return "0246 4206";
		case '/': return "4006";
		case '+': return "0343 2125";
		case '-': return "0333";
		case '.': return "0506";
		default: return "";
	}
}


/** Writes with lines instead of a font. The MetaModule leaves a font's text behind when its patch view
is closed and opened again, so new text would show on top of the old. Lines are cleared every time. */
static void drawLetters(NVGcontext* vg, float x, float y, const std::string& s, float size, NVGcolor color, int align) {
	const float unit = size * 0.14f, across = unit * 0.8f, gap = unit * 1.8f;
	auto widthOf = [&](char c) {
		int widest = c == ' ' ? 2 : 0;
		for (const char* p = letterLines(c); *p; p += *p == ' ' ? 1 : 2) {
			if (*p != ' ')
				widest = std::max(widest, *p - '0');
		}
		return widest * across;
	};
	float width = -gap;
	for (char c : s)
		width += widthOf(c) + gap;
	if (align & NVG_ALIGN_CENTER)
		x -= width / 2;
	else if (align & NVG_ALIGN_RIGHT)
		x -= width;
	nvgBeginPath(vg);
	for (char c : s) {
		bool start = true;
		for (const char* p = letterLines(c); *p;) {
			if (*p == ' ') {
				start = true;
				p++;
				continue;
			}
			float px = x + (p[0] - '0') * across, py = y + (p[1] - '0' - 3) * unit;
			if (start)
				nvgMoveTo(vg, px, py);
			else
				nvgLineTo(vg, px, py);
			start = false;
			p += 2;
		}
		x += widthOf(c) + gap;
	}
	nvgStrokeColor(vg, color);
	// The MetaModule thins wide lines when it shrinks them, so the large words ask for more.
	nvgStrokeWidth(vg, size * (size > 50.f ? 0.18f : 0.12f));
	nvgStroke(vg);
}


struct Screen : TransparentWidget {
	Shorthand* module;
	const float strip = mm2px(9.f);
	/** For the large text: the state last drawn, and when it changed. */
	std::string shownState = "none yet";
	double stateChanged = -1e6;

	static void line(NVGcontext* vg, float x1, float y1, float x2, float y2, NVGcolor color, float width) {
		nvgBeginPath(vg);
		nvgMoveTo(vg, x1, y1);
		nvgLineTo(vg, x2, y2);
		nvgStrokeColor(vg, color);
		nvgStrokeWidth(vg, SMALL_SCREEN ? std::max(width, 1.6f) : width);
		nvgStroke(vg);
	}

	static void text(NVGcontext* vg, float x, float y, std::string s, float size, NVGcolor color, int align) {
		if (SMALL_SCREEN) {
			drawLetters(vg, x, y, s, size, color, align);
			return;
		}
		std::shared_ptr<window::Font> font = loadPanelFont();
		if (!font || font->handle < 0)
			return;
		nvgFontFaceId(vg, font->handle);
		nvgFontSize(vg, size);
		nvgFillColor(vg, color);
		nvgTextAlign(vg, align | NVG_ALIGN_MIDDLE);
		nvgText(vg, x, y, s.c_str(), NULL);
	}

	float yOf(float height) {
		float plot = box.size.y - strip;
		// A little room above and below, so the line isn't cut in half at the edges.
		return strip + 2.f + (plot - 4.f) * (1.f - height);
	}

	double beats() {
		return module ? module->length : 16.0;
	}

	static float demoHeight(float p) {
		float a = 2.f * float(M_PI) * p;
		return 0.5f + 0.46f * (0.62f * std::sin(a + 0.3f) + 0.24f * std::sin(3.f * a + 0.6f));
	}

	void drawGrid(NVGcontext* vg) {
		const NVGcolor faint = nvgRGB(0x2a, 0x2a, 0x2a), label = nvgRGB(0x99, 0x99, 0x99);
		int n = (int) std::round(beats());
		float perBeat = box.size.x / n;
		// Bars are numbered, with some left out when there are too many. A bar or less numbers its beats.
		int every = BEATS_PER_BAR;
		while (n / every > 8)
			every *= 2;
		bool single = n <= BEATS_PER_BAR;
		for (int b = 0; b < n; b++) {
			bool bar = b % every == 0;
			if (b > 0 && (bar || perBeat > 12.f || (b % BEATS_PER_BAR == 0 && perBeat * BEATS_PER_BAR > 12.f)))
				line(vg, b * perBeat, strip, b * perBeat, box.size.y, bar ? nvgRGB(0x66, 0x66, 0x66) : faint, bar ? 1.f : 0.8f);
			if (bar || single) {
				std::string s = single ? string::f("1.%d", b + 1) : string::f("%d", b / BEATS_PER_BAR + 1);
				text(vg, b * perBeat + 4.f, box.size.y - 10.f, s, 14.f, label, NVG_ALIGN_LEFT);
			}
		}
		bool bipolar = !module || module->bipolar;
		for (int k = 1; k < 4; k++) {
			bool zero = bipolar && k == 2;
			line(vg, 0, yOf(k / 4.f), box.size.x, yOf(k / 4.f), zero ? nvgRGB(0xbb, 0xbb, 0xbb) : faint, 0.9f);
		}
		int volts = (int) RANGES[module ? module->range : 2];
		text(vg, box.size.x - 4.f, strip + 11.f, string::f("+%d", volts), 14.f, label, NVG_ALIGN_RIGHT);
		text(vg, box.size.x - 4.f, box.size.y - 10.f, bipolar ? string::f("-%d", volts) : "0", 14.f, label, NVG_ALIGN_RIGHT);
	}

	/** Draws the shape, with the part recorded in this take in red. */
	void drawShape(NVGcontext* vg, float gain, float alpha) {
		// The MetaModule's screen has 0.63 pixels to each of Rack's. A point for every other one will do.
		int columns = (int) (box.size.x * (SMALL_SCREEN ? 0.316f : 1.f));
		int count = module ? module->countOf(module->length) : columns;
		int steps = std::min(columns, count);
		bool recording = module && module->recState == Shorthand::REC_ON;
		uint32_t take = module ? module->take.load() : 0;
		auto stroke = [&](bool red) {
			nvgLineJoin(vg, NVG_ROUND);
			NVGcolor color = red ? COLOR_REC : COLOR_WAVE;
			nvgStrokeColor(vg, SMALL_SCREEN ? nvgLerpRGBA(nvgRGB(0x0a, 0x0a, 0x0a), color, alpha) : nvgTransRGBAf(color, alpha));
			nvgStrokeWidth(vg, (red ? 3.f : 2.4f) + (SMALL_SCREEN ? 0.8f : 0.f));
			nvgStroke(vg);
		};
		bool red = false, started = false;
		float y = 0.f;
		for (int c = 0; c < steps; c++) {
			// With several points per pixel, one for each column will do, unless there is a peak or a dip
			// inside it. Then draw its lowest and highest, so that it isn't lost.
			int a = (int) ((int64_t) c * count / steps), b = (int) ((int64_t) (c + 1) * count / steps);
			float x = box.size.x * c / steps;
			float first, last;
			bool peak = false, nowRed = false;
			if (module) {
				const std::vector<float>& points = module->points;
				if (recording) {
					// Where the recording meets the old shape, keep to one or the other.
					nowRed = module->marks[a] == take;
					int end = a + 1;
					while (end < b && (module->marks[end] == take) == nowRed)
						end++;
					b = end;
				}
				float lo = points[a], hi = points[a];
				for (int k = a; k < b; k++) {
					lo = std::min(lo, points[k]);
					hi = std::max(hi, points[k]);
				}
				bool rising = points[b - 1] >= points[a];
				peak = lo < std::min(points[a], points[b - 1]) || hi > std::max(points[a], points[b - 1]);
				first = yOf(module->voltsToHeight(!peak ? points[a] : rising ? lo : hi, gain));
				last = !peak ? first : yOf(module->voltsToHeight(rising ? hi : lo, gain));
			}
			else {
				first = last = yOf(demoHeight(float(c) / steps));
			}
			if (!started || nowRed != red) {
				if (started)
					stroke(red);
				nvgBeginPath(vg);
				nvgMoveTo(vg, x, first);
				started = true;
				red = nowRed;
			}
			else {
				nvgLineTo(vg, x, first);
			}
			if (peak)
				nvgLineTo(vg, x + 0.5f * box.size.x / columns, last);
			y = last;
		}
		nvgLineTo(vg, box.size.x, y);
		stroke(red);
	}

	void drawWave(NVGcontext* vg) {
		float gain = module ? module->gain : 1.f;
		bool changed = std::fabs(gain - 1.f) > 0.001f;
		drawShape(vg, 1.f, changed ? 0.3f : 1.f);
		if (changed)
			drawShape(vg, gain, 1.f);
	}

	void drawPlayHead(NVGcontext* vg) {
		float x = box.size.x * 0.31f, height = demoHeight(0.31f);
		bool recording = false;
		if (module) {
			recording = module->recState == Shorthand::REC_ON;
			x = box.size.x * clamp((float) (module->position / module->length), 0.f, 1.f);
			float volts = recording ? module->heightToVolts(module->recValue) : module->voltsAt(module->position);
			height = module->voltsToHeight(volts, module->gain);
		}
		NVGcolor color = recording ? COLOR_REC : nvgRGB(0xff, 0xff, 0xff);
		line(vg, x, strip, x, box.size.y, color, 1.4f);
		nvgBeginPath(vg);
		nvgCircle(vg, x, yOf(height), 4.4f);
		nvgFillColor(vg, color);
		nvgFill(vg);
	}

	void drawArrow(NVGcontext* vg, float x, float y, int direction, NVGcolor color) {
		line(vg, x - 7.f, y, x + 7.f, y, color, 1.4f);
		for (int side = -1; side <= 1; side += 2) {
			bool head = direction == Shorthand::BACK_AND_FORTH || (direction == Shorthand::FORWARD) == (side > 0);
			if (!head)
				continue;
			line(vg, x + side * 7.f, y, x + side * 3.f, y - 3.5f, color, 1.4f);
			line(vg, x + side * 7.f, y, x + side * 3.f, y + 3.5f, color, 1.4f);
		}
	}

	/** What the module is doing, which isn't always what the transport knob points at. */
	void drawStatus(NVGcontext* vg) {
		float y = strip / 2, x = 13.f;
		std::string s = "PLAY 2.1";
		NVGcolor color = COLOR_PLAY;
		enum { SQUARE, BARS, TRIANGLE, DOT } icon = TRIANGLE;
		if (module) {
			int beat = clamp((int) module->position, 0, (int) module->length - 1);
			std::string place = string::f(" %d.%d", beat / BEATS_PER_BAR + 1, beat % BEATS_PER_BAR + 1);
			s = "PLAY" + place;
			if (module->recState != Shorthand::REC_OFF) {
				icon = DOT;
				color = COLOR_REC;
				s = module->recState == Shorthand::REC_ON ? "REC" + place : module->counting && !module->beforeCount() ? "COUNT" : "READY";
			}
			else if (!module->running) {
				bool stopped = module->transport == Shorthand::STOP;
				icon = stopped ? SQUARE : BARS;
				color = nvgRGB(0xdd, 0xdd, 0xdd);
				s = stopped ? "STOP" : "PAUSE" + place;
			}
		}
		nvgBeginPath(vg);
		if (icon == SQUARE)
			nvgRect(vg, x - 4.5f, y - 4.5f, 9.f, 9.f);
		else if (icon == BARS) {
			nvgRect(vg, x - 4.5f, y - 5.f, 3.f, 10.f);
			nvgRect(vg, x + 1.f, y - 5.f, 3.f, 10.f);
		}
		else if (icon == TRIANGLE) {
			nvgMoveTo(vg, x - 5.f, y - 6.f);
			nvgLineTo(vg, x + 6.f, y);
			nvgLineTo(vg, x - 5.f, y + 6.f);
			nvgClosePath(vg);
		}
		else
			nvgCircle(vg, x, y, 4.f);
		nvgFillColor(vg, color);
		nvgFill(vg);
		text(vg, x + 11.f, y, s, 16.f, color, NVG_ALIGN_LEFT);

		const NVGcolor plain = nvgRGB(0xdd, 0xdd, 0xdd);
		std::string lengthText = beatsText(beats());
		for (char& c : lengthText)
			c = std::toupper(c);
		std::string speedText = module ? module->speedText() : "x1";
		int direction = module ? module->direction : 0;
		if (SMALL_SCREEN) {
			// Fewer of them, further apart, since the MetaModule can show the whole module at half size.
			text(vg, box.size.x * 0.5f, y, lengthText, 16.f, plain, NVG_ALIGN_CENTER);
			text(vg, box.size.x * 0.75f, y, speedText, 16.f, plain, NVG_ALIGN_CENTER);
			drawArrow(vg, box.size.x * 0.94f, y, direction, plain);
			return;
		}
		text(vg, box.size.x * 0.37f, y, lengthText, 16.f, plain, NVG_ALIGN_CENTER);
		text(vg, box.size.x * 0.505f, y, speedText, 16.f, plain, NVG_ALIGN_CENTER);
		drawArrow(vg, box.size.x * 0.61f, y, direction, plain);
		text(vg, box.size.x * 0.74f, y, !module || module->sync ? "SYNC" : "FREE", 16.f, plain, NVG_ALIGN_CENTER);
		int volts = (int) RANGES[module ? module->range : 2];
		bool bipolar = !module || module->bipolar;
		text(vg, box.size.x * 0.9f, y, string::f(bipolar ? "\u00b1%d V" : "0-%d V", volts), 16.f, plain, NVG_ALIGN_CENTER);
	}

	void drawCountIn(NVGcontext* vg) {
		if (!module || module->recState != Shorthand::REC_COUNT_IN)
			return;
		std::string s = "READY";
		float size = 30.f;
		float y = strip + (box.size.y - strip) / 2;
		if (module->waitingForClock()) {
			s = "WAITING FOR CLOCK";
		}
		else if (module->counting && !module->beforeCount()) {
			s = std::to_string(module->countInNumber());
			size = 100.f;
		}
		text(vg, box.size.x / 2, y, s, size, COLOR_REC, NVG_ALIGN_CENTER);
	}

	/** MetaModule only: PLAY, RECORD, PAUSE or STOP across the screen for a moment when it changes. The
	count-in has its own large text. */
	void drawNewState(NVGcontext* vg) {
		if (!module)
			return;
		std::string state = "PAUSE";
		NVGcolor color = nvgRGB(0xff, 0xff, 0xff);
		if (module->recState == Shorthand::REC_COUNT_IN) {
			state = "";
		}
		else if (module->recState == Shorthand::REC_ON) {
			state = "RECORD";
			color = COLOR_REC;
		}
		else if (module->running) {
			state = "PLAY";
			color = COLOR_PLAY;
		}
		else if (module->transport == Shorthand::STOP) {
			state = "STOP";
		}
		double now = system::getTime();
		if (state != shownState) {
			// Not when the module has only just come into view.
			if (shownState != "none yet")
				stateChanged = now;
			shownState = state;
		}
		if (!state.empty() && now - stateChanged < 1.0)
			text(vg, box.size.x / 2, strip + (box.size.y - strip) / 2, state, 100.f, color, NVG_ALIGN_CENTER);
	}

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
		nvgFillColor(args.vg, nvgRGB(0x0a, 0x0a, 0x0a));
		nvgFill(args.vg);
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, strip);
		nvgFillColor(args.vg, nvgRGB(0x1a, 0x1a, 0x1a));
		nvgFill(args.vg);
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
		nvgStrokeColor(args.vg, nvgRGB(0x77, 0x77, 0x77));
		nvgStrokeWidth(args.vg, 1.f);
		nvgStroke(args.vg);
	}

	void drawLayer(const DrawArgs& args, int layer) override {
		if (layer != 1)
			return;
		nvgSave(args.vg);
		nvgScissor(args.vg, 0, 0, box.size.x, box.size.y);
		drawGrid(args.vg);
		drawWave(args.vg);
		drawPlayHead(args.vg);
		drawStatus(args.vg);
		drawCountIn(args.vg);
		if (SMALL_SCREEN)
			drawNewState(args.vg);
		nvgRestore(args.vg);
	}
};


/** Two-position switch with a light handle that stands out. */
struct TwoWaySwitch : app::SvgSwitch {
	TwoWaySwitch() {
		shadow->opacity = 0.f;
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/switches/two-way-down.svg")));
		addFrame(Svg::load(asset::plugin(pluginInstance, "res/switches/two-way-up.svg")));
	}
};


#if defined METAMODULE || defined SHORTHAND_LIKE_METAMODULE
/** The record knob, in the same silver as the MetaModule's other knobs. */
struct RecordKnob : app::SvgKnob {
	RecordKnob() {
		minAngle = -0.83f * M_PI;
		maxAngle = 0.83f * M_PI;
		setSvg(Svg::load(asset::plugin(pluginInstance, "res/knobs/silver-knob-large.svg")));
	}
};
#else
using RecordKnob = RoundHugeBlackKnob;
#endif


#ifndef METAMODULE
/** Swaps the whole shape, for Rack's undo history. */
struct ShapeAction : history::ModuleAction {
	std::vector<float> before, after;
	/** A standard shape puts back LENGTH and SPEED too. */
	bool isShape = false;
	Shorthand::Knobs knobsBefore, knobsAfter;

	void undo() override {
		Shorthand* module = dynamic_cast<Shorthand*>(APP->engine->getModule(moduleId));
		if (!module)
			return;
		// Not known until now, since the recording may still have been going.
		after = module->points;
		module->setPoints(before);
		knobsAfter = module->knobs();
		if (isShape)
			module->setKnobs(knobsBefore);
	}
	void redo() override {
		Shorthand* module = dynamic_cast<Shorthand*>(APP->engine->getModule(moduleId));
		if (!module || after.empty())
			return;
		module->setPoints(after);
		if (isShape)
			module->setKnobs(knobsAfter);
	}
};

static void pushShape(Shorthand* module, std::string name, std::vector<float> before, Shorthand::Knobs knobsBefore) {
	ShapeAction* h = new ShapeAction;
	h->name = name;
	h->moduleId = module->id;
	h->before = std::move(before);
	h->isShape = module->takeIsShape;
	h->knobsBefore = knobsBefore;
	APP->history->push(h);
}
#endif


struct ShorthandWidget : ModuleWidget {
	uint32_t seenTake = 0;

	void label(float x, float y, std::string text, float size = 9.5f) {
		addPanelArt(this, new PanelLabel(Vec(x, y), text, size));
	}

	void toggle(float x, float y, float labelY, int param, std::string name, bool onOff = true) {
		// The longer names are smaller, to fit inside their blocks.
		label(x, labelY, name, name.size() > 6 ? 8.4f : 9.5f);
		float left = x - 2.6f;
		addParam(createParamCentered<TwoWaySwitch>(mm2px(Vec(left, y)), module, param));
		label(left + (onOff ? 5.6f : 4.9f), y - 2.f, onOff ? "ON" : "BI", 8.9f);
		label(left + (onOff ? 6.1f : 5.9f), y + 2.f, onOff ? "OFF" : "UNI", 8.9f);
	}

	ShorthandWidget(Shorthand* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Shorthand.svg")));
		addScrews(this);
		const float width = 167.64f;
		label(width / 2, 5.4f, "SHORTHAND", TITLE_SIZE);

		Screen* screen = createWidget<Screen>(mm2px(Vec(3.f, 11.5f)));
		screen->box.size = mm2px(Vec(width - 6.f, 74.f));
		screen->module = module;
		addChild(screen);

		// Nine columns to the right of the record knob, in two rows.
		const float label1 = 89.6f, row1 = 96.8f, label2 = 106.6f, row2 = 114.f;
		auto column = [&](int c) { return 30.f + (width - 33.f) / 9.f * (c - 0.5f); };
		auto knob = [&](int c, float y, float labelY, int param, std::string name) {
			label(column(c), labelY, name);
			addParam(createParamCentered<SmallKnob>(mm2px(Vec(column(c), y)), module, param));
		};

		// Clicks from one stop to the next. On the MetaModule the values still move in steps.
		auto detentKnob = [&](int c, float y, float labelY, int param, std::string name, std::function<float(float)> detent) {
#ifdef METAMODULE
			knob(c, y, labelY, param, name);
#else
			label(column(c), labelY, name);
			DetentKnob* k = createParamCentered<DetentKnob>(mm2px(Vec(column(c), y)), module, param);
			k->detent = detent;
			addParam(k);
#endif
		};

		label(15.5f, label1, "RECORD", 11.2f);
		addParam(createParamCentered<RecordKnob>(mm2px(Vec(15.5f, 105.2f)), module, Shorthand::RECORD_KNOB_PARAM));

		detentKnob(1, row1, label1, Shorthand::SPEED_PARAM, "SPEED", [=](float x) { return module->speedDetent(x); });
		toggle(column(2), row1, label1, Shorthand::SYNC_PARAM, "SYNC");
		knob(3, row1, label1, Shorthand::DIR_PARAM, "DIR");
		detentKnob(4, row1, label1, Shorthand::LENGTH_PARAM, "LENGTH", lengthDetent);
		toggle(column(5), row1, label1, Shorthand::POLARITY_PARAM, "POLARITY", false);
		knob(6, row1, label1, Shorthand::RANGE_PARAM, "RANGE");

		float x = (column(1) + column(2)) / 2;
		addParam(createParamCentered<SmallKnob>(mm2px(Vec(x, row2)), module, Shorthand::TRANSPORT_PARAM));
		label(x - 9.3f, row2 + 4.f, "STOP");
		label(x - 10.1f, row2 - 3.2f, "PAUSE");
		label(x + 9.1f, row2 - 3.2f, "PLAY");
		label(x + 8.4f, row2 + 4.f, "REC");
		addChild(createLightCentered<SmallLight<GreenLight>>(mm2px(Vec(x + 15.f, row2 - 3.2f)), module, Shorthand::PLAY_LIGHT));
		addChild(createLightCentered<SmallLight<RedLight>>(mm2px(Vec(x + 15.f, row2 + 4.f)), module, Shorthand::REC_LIGHT));
		toggle(column(3), row2, label2, Shorthand::COUNT_IN_PARAM, "COUNT-IN");
		toggle(column(4), row2, label2, Shorthand::LOOP_REC_PARAM, "LOOP REC");
		detentKnob(5, row2, label2, Shorthand::BPM_PARAM, "BPM", [](float x) { return std::round(x); });
		knob(6, row2, label2, Shorthand::DEPTH_PARAM, "DEPTH");

		auto input = [&](int c, float y, float labelY, int id, std::string name) {
			label(column(c), labelY, name);
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(column(c), y)), module, id));
		};
		auto output = [&](int c, float y, float labelY, int id, std::string name) {
			label(column(c), labelY, name);
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(column(c), y)), module, id));
		};
		input(7, row1, label1, Shorthand::AMP_INPUT, "AMP CV");
		input(8, row1, label1, Shorthand::RESET_INPUT, "RESET");
		output(9, row1, label1, Shorthand::LFO_OUTPUT, "OUT");
		input(7, row2, label2, Shorthand::REC_INPUT, "REC");
		input(8, row2, label2, Shorthand::CLOCK_INPUT, "CLOCK");
		output(9, row2, label2, Shorthand::CLICK_OUTPUT, "CLICK");
#ifndef METAMODULE
		stripForPanelBaking(this);
#endif
	}

#ifndef METAMODULE
	/** Space plays or pauses, S stops and R records, on their own only: Ctrl+S and the like are Rack's. */
	static int transportKey(int key, const std::string& keyName, int mods) {
		if (mods & RACK_MOD_MASK)
			return Shorthand::KEY_NONE;
		if (key == GLFW_KEY_SPACE)
			return Shorthand::KEY_PLAY;
		if (keyName == "s")
			return Shorthand::KEY_STOP;
		if (keyName == "r")
			return Shorthand::KEY_REC;
		return Shorthand::KEY_NONE;
	}

	/** Rack sends keys to the module under the mouse, also while one of its knobs is being turned. */
	void onHoverKey(const HoverKeyEvent& e) override {
		ModuleWidget::onHoverKey(e);
		Shorthand* module = getModule<Shorthand>();
		if (e.isConsumed() || !module || module->isBypassed())
			return;
		int key = transportKey(e.key, e.keyName, e.mods);
		if (key == Shorthand::KEY_NONE || (e.action != GLFW_PRESS && e.action != GLFW_REPEAT))
			return;
		// Holding a key down counts once.
		if (e.action == GLFW_PRESS)
			module->keysPressed |= key;
		e.consume(this);
	}

	void step() override {
		ModuleWidget::step();
		Shorthand* module = getModule<Shorthand>();
		if (module && module->haveTake && module->take != seenTake) {
			seenTake = module->take;
			pushShape(module, module->takeIsShape ? "standard LFO shape" : "record LFO", module->beforeTake(), module->otherKnobs);
		}
	}
#endif

	void appendContextMenu(Menu* menu) override {
		Shorthand* module = getModule<Shorthand>();
		menu->addChild(new MenuSeparator);
		menu->addChild(createSubmenuItem("Standard shapes", "", [=](Menu* menu) {
			static const std::vector<std::string> shapes = {"Sine", "Triangle", "Saw", "Square"};
			for (int shape = 0; shape < (int) shapes.size(); shape++)
				menu->addChild(createSubmenuItem(shapes[shape], "", [=](Menu* menu) {
					// How long each cycle is, in beats.
					static const std::vector<std::pair<std::string, double>> timings = {
						{"1/16 note", 0.25}, {"1/8 note", 0.5}, {"1/4 note", 1}, {"1/2 note", 2}, {"Whole note", 4},
						{"2 measures", 8}, {"4 measures", 16}, {"8 measures", 32}, {"16 measures", 64},
					};
					for (const auto& timing : timings) {
						double beats = timing.second;
						menu->addChild(createMenuItem(timing.first, "", [=]() { module->setStandardShape(shape, beats); }));
					}
				}));
		}));
		std::string last = module->takeIsShape ? "standard shape" : "last recording";
		menu->addChild(createMenuItem((module->takeUndone ? "Redo " : "Undo ") + last, "", [=]() {
#ifndef METAMODULE
			module->endRecording();
			pushShape(module, std::string(module->takeUndone ? "redo " : "undo ") + (module->takeIsShape ? "standard shape" : "recording"), module->points, module->knobs());
#endif
			module->toggleTake();
		}, !module->haveTake));
		static const std::vector<int> rates = {1, 2, 4, 24, 48};
		menu->addChild(createIndexSubmenuItem("Clock pulses per beat",
			{"1 (quarter notes)", "2 (eighth notes)", "4 (sixteenth notes)", "24 PPQN", "48 PPQN"},
			[=]() { return std::find(rates.begin(), rates.end(), module->pulsesPerBeat) - rates.begin(); },
			[=](size_t k) { module->setPulsesPerBeat(rates[k]); }));
		menu->addChild(createIndexSubmenuItem("Count-in length", {"1 measure", "2 measures"},
			[=]() { return module->countInBars - 1; },
			[=](size_t k) { module->countInBars = k + 1; }));
		menu->addChild(createIndexSubmenuItem("Snap start of recording to", SNAP_NAMES,
			[=]() { return snapIndex(module->recSnap); },
			[=](size_t k) { module->recSnap = SNAPS[k]; }));
#ifndef METAMODULE
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Space: play or pause. S: stop. R: record."));
#endif
	}
};


} // namespace shorthand


Model* modelShorthand = createModel<shorthand::Shorthand, shorthand::ShorthandWidget>("Shorthand");
