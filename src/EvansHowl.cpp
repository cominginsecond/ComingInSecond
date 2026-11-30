#include "house_style.hpp"


// EVAN'S HOWL: four chiptune oscillators after the Mutable Instruments Edges
// manual. Channels 1-3 are pulse waves with fixed widths or a CV-controlled width; channel 4 is a
// sine, triangle, NES-style triangle or one of three noises. Each channel has a gate input (a
// binary VCA, or the clock of a short recorded sequence), a 1V/oct input normalled down from the
// channel above, an FM input, its own output and a mixer level. Channel 1 can hard-sync channel 2
// and ring-modulate channels 2 and 3.

static const int NUM_CHANNELS = 4;
static const int MAX_STEPS = 8;
static const int NUM_WAVES = 6;
/** A gate is high above 0.7 V. */
static const float GATE_HIGH = 0.7f;
static const float GATE_LOW = 0.5f;
/** How long a WAVE button is held to enter or leave settings mode. */
static const float HOLD_SECONDS = 1.f;
/** Individual outputs are +/-5 V. */
static const float OUT_VOLTS = 5.f;

static const char* PULSE_NAMES[NUM_WAVES] = {"50%", "66%", "75%", "87%", "95%", "PWM"};
static const float PULSE_WIDTHS[NUM_WAVES - 1] = {0.5f, 0.66f, 0.75f, 0.87f, 0.95f};
static const int PWM_WAVE = NUM_WAVES - 1;

enum Wave4 {
	WAVE4_SINE,
	WAVE4_TRIANGLE,
	WAVE4_NES_TRIANGLE,
	WAVE4_SAMPLE_HOLD,
	WAVE4_NOISE_LONG,
	WAVE4_NOISE_SHORT,
};
static const char* WAVE4_NAMES[NUM_WAVES] = {"SINE", "TRI", "NES TRI", "S&H", "NOISE L", "NOISE S"};
/** The noise shift register is clocked this many times per cycle of the channel's frequency. */
static const float NOISE_CLOCK_RATIO = 32.f;


/** A band-limited pulse wave: a phase accumulator with minBLEP-corrected edges. Supports hard
sync at a point inside the sample. */
struct PulseOsc {
	float phase = 0.f;
	dsp::MinBlepGenerator<16, 16, float> blep;
	/** When the phase last wrapped during process(), as a fraction of the sample (0 to 1), or -1. */
	float wrapTau = -1.f;

	static float level(float phase, float width) {
		return phase < width ? 1.f : -1.f;
	}

	void insert(float tau, float jump) {
		// insertDiscontinuity() wants -1 < p <= 0.
		blep.insertDiscontinuity(clamp(tau - 1.f, -0.9999f, 0.f), jump);
	}

	/** Moves the phase from tau0 to tau1 (fractions of the current sample), adding the edges it
	crosses. */
	void advance(float tau0, float tau1, float dt, float width) {
		float ph = phase + dt * (tau1 - tau0);
		if (phase < width && ph >= width)
			insert(tau0 + (width - phase) / dt, -2.f);
		if (ph >= 1.f) {
			float tau = tau0 + (1.f - phase) / dt;
			insert(tau, 2.f);
			wrapTau = tau;
			ph -= 1.f;
			if (ph >= width)
				insert(tau0 + (1.f + width - phase) / dt, -2.f);
		}
		phase = ph;
	}

	/** One sample. syncTau is where a hard sync resets the phase (0 to 1), or negative for none.
	Returns -1 to 1. */
	float process(float dt, float width, float syncTau = -1.f) {
		wrapTau = -1.f;
		if (syncTau >= 0.f) {
			advance(0.f, syncTau, dt, width);
			float before = level(phase, width);
			phase = 0.f;
			float after = level(phase, width);
			if (after != before)
				insert(syncTau, after - before);
			advance(syncTau, 1.f, dt, width);
		}
		else {
			advance(0.f, 1.f, dt, width);
		}
		return level(phase, width) + blep.process();
	}
};


/** Channel 4: sine, triangles and noises. */
struct WaveOsc {
	float phase = 0.f;
	float noisePhase = 0.f;
	uint16_t lfsr = 1;
	float held = 0.f;

	float process(float dt, int wave) {
		phase += dt;
		bool wrapped = phase >= 1.f;
		if (wrapped)
			phase -= std::floor(phase);

		switch (wave) {
			case WAVE4_SINE:
				return std::sin(2.f * M_PI * phase);
			case WAVE4_TRIANGLE:
				return 1.f - 4.f * std::fabs(phase - 0.5f);
			case WAVE4_NES_TRIANGLE: {
				// 32 steps per cycle over 16 levels: down 15..0, then up 0..15.
				int step = std::min((int) (phase * 32.f), 31);
				int lvl = step < 16 ? 15 - step : step - 16;
				return lvl / 7.5f - 1.f;
			}
			case WAVE4_SAMPLE_HOLD:
				if (wrapped)
					held = random::uniform() * 2.f - 1.f;
				return held;
			default: {
				// NES noise: a 15-bit shift register. Long mode feeds back bit 0 XOR bit 1 (32767-step
				// cycle); short mode feeds back bit 0 XOR bit 6 (93-step cycle).
				int tap = wave == WAVE4_NOISE_SHORT ? 6 : 1;
				noisePhase += dt * NOISE_CLOCK_RATIO;
				int clocks = 0;
				while (noisePhase >= 1.f && clocks < 64) {
					noisePhase -= 1.f;
					uint16_t bit = (lfsr ^ (lfsr >> tap)) & 1;
					lfsr = (lfsr >> 1) | (bit << 14);
					clocks++;
				}
				if (noisePhase >= 1.f)
					noisePhase -= std::floor(noisePhase);
				return (lfsr & 1) ? -1.f : 1.f;
			}
		}
	}
};


struct EvansHowl : Module {
	enum ParamId {
		ENUMS(FREQ_PARAM, NUM_CHANNELS),
		ENUMS(LEVEL_PARAM, NUM_CHANNELS),
		ENUMS(WAVE_PARAM, NUM_CHANNELS),
		SYNC12_PARAM,
		RING12_PARAM,
		RING13_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		ENUMS(GATE_INPUT, NUM_CHANNELS),
		ENUMS(VOCT_INPUT, NUM_CHANNELS),
		ENUMS(MOD_INPUT, NUM_CHANNELS),
		INPUTS_LEN
	};
	enum OutputId {
		ENUMS(OUT_OUTPUT, NUM_CHANNELS),
		MIX_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		ENUMS(CHANNEL_LIGHT, NUM_CHANNELS),
		LIGHTS_LEN
	};

	enum Mode {
		MODE_PLAY,
		MODE_SETTINGS,
		MODE_RECORD,
	};

	// Saved state.
	int wave[NUM_CHANNELS] = {};
	bool quantize[NUM_CHANNELS] = {};
	bool seqOn[NUM_CHANNELS] = {};
	/** Recorded sequences, in volts relative to the first step. */
	float seq[NUM_CHANNELS][MAX_STEPS] = {};
	int seqLen[NUM_CHANNELS] = {};

	// Runtime state.
	PulseOsc pulse[3];
	WaveOsc osc4;
	dsp::SchmittTrigger gateTrigger[NUM_CHANNELS];
	int seqStep[NUM_CHANNELS] = {};
	bool buttonHeld[NUM_CHANNELS] = {};
	float holdTime[NUM_CHANNELS] = {};
	bool holdFired[NUM_CHANNELS] = {};
	Mode mode = MODE_PLAY;
	/** The channel being set up in settings or record mode. */
	int selected = 0;
	int recStep = 0;
	float recPitch[MAX_STEPS] = {};
	float blinkPhase = 0.f;
	dsp::ClockDivider lightDivider;

	EvansHowl() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		for (int i = 0; i < NUM_CHANNELS; i++) {
			std::string n = string::f("Channel %d", i + 1);
			configParam(FREQ_PARAM + i, -3.f, 3.f, 0.f, n + " frequency", " Hz", 2.f, dsp::FREQ_C4);
			configParam(LEVEL_PARAM + i, 0.f, 1.f, 1.f, n + " mix level", "%", 0.f, 100.f);
			configButton(WAVE_PARAM + i, n + " waveform (hold for settings)");
			configInput(GATE_INPUT + i, n + " gate");
			configInput(VOCT_INPUT + i, n + " 1V/octave pitch");
			configInput(MOD_INPUT + i, i < 3 ? n + " FM (pulse width in PWM mode)" : n + " FM");
			configOutput(OUT_OUTPUT + i, n);
			configLight(CHANNEL_LIGHT + i, n);
		}
		inputInfos[GATE_INPUT + 1]->description = "Normalled from channel 1";
		inputInfos[GATE_INPUT + 2]->description = "Normalled from channel 2";
		inputInfos[GATE_INPUT + 3]->description = "Normalled from channel 3";
		inputInfos[VOCT_INPUT + 1]->description = "Normalled from channel 1";
		inputInfos[VOCT_INPUT + 2]->description = "Normalled from channel 2";
		inputInfos[VOCT_INPUT + 3]->description = "Normalled from channel 3";
		outputInfos[OUT_OUTPUT + 0]->description = "Patching it takes the channel out of the mix";
		outputInfos[OUT_OUTPUT + 1]->description = "Patching it takes the channel out of the mix";
		outputInfos[OUT_OUTPUT + 2]->description = "Patching it takes the channel out of the mix";
		outputInfos[OUT_OUTPUT + 3]->description = "Patching it takes the channel out of the mix";
		configSwitch(SYNC12_PARAM, 0.f, 1.f, 0.f, "Channel 1 hard-syncs channel 2", {"Off", "On"});
		configSwitch(RING12_PARAM, 0.f, 1.f, 0.f, "Channel 1 ring-modulates channel 2", {"Off", "On"});
		configSwitch(RING13_PARAM, 0.f, 1.f, 0.f, "Channel 1 ring-modulates channel 3", {"Off", "On"});
		configOutput(MIX_OUTPUT, "Mix");
		lightDivider.setDivision(32);
	}

	void onReset() override {
		for (int i = 0; i < NUM_CHANNELS; i++) {
			wave[i] = 0;
			quantize[i] = false;
			seqOn[i] = false;
			seqLen[i] = 0;
			seqStep[i] = 0;
		}
		mode = MODE_PLAY;
	}

	/** The first patched jack at or above channel i (inputs are normalled down the panel), or -1. */
	int normalledInput(int firstId, int i) {
		for (int j = i; j >= 0; j--)
			if (inputs[firstId + j].isConnected())
				return firstId + j;
		return -1;
	}

	void clearSequence(int c) {
		seqLen[c] = 0;
		seqStep[c] = 0;
	}

	// Buttons.

	void onShortPress(int b) {
		if (mode == MODE_PLAY) {
			wave[b] = (wave[b] + 1) % NUM_WAVES;
		}
		else if (mode == MODE_SETTINGS) {
			if (b == 0)
				quantize[selected] ^= true;
			else if (b == 1) {
				seqOn[selected] ^= true;
				seqStep[selected] = 0;
			}
			else if (b == 2) {
				mode = MODE_RECORD;
				recStep = 0;
			}
			// Button 4 starts calibration on the hardware; Rack needs none.
		}
		else if (mode == MODE_RECORD) {
			// The current step is shown on LED (recStep % 4). The next LED's button stores this step
			// and moves on; the current LED's button stores it and ends the sequence.
			int current = recStep % 4;
			int next = (recStep + 1) % 4;
			if (b == next || b == current) {
				recPitch[recStep] = currentKnobPitch(selected);
				bool stop = b == current || recStep + 1 >= MAX_STEPS;
				recStep++;
				if (stop)
					finishRecording();
			}
		}
	}

	void onLongPress(int b) {
		if (mode == MODE_PLAY) {
			mode = MODE_SETTINGS;
			selected = b;
		}
		else {
			// Leaving record mode this way discards the take.
			mode = MODE_PLAY;
		}
	}

	void finishRecording() {
		int c = selected;
		seqLen[c] = recStep;
		for (int s = 0; s < recStep; s++)
			seq[c][s] = recPitch[s] - recPitch[0];
		seqStep[c] = 0;
		seqOn[c] = true;
		mode = MODE_PLAY;
	}

	/** FREQ knob plus 1V/oct input, quantized if the channel is set to. */
	float currentKnobPitch(int c) {
		float pitch = params[FREQ_PARAM + c].getValue();
		int voct = normalledInput(VOCT_INPUT, c);
		if (voct >= 0)
			pitch += inputs[voct].getVoltage();
		return pitch;
	}

	void processButtons(float dt) {
		for (int b = 0; b < NUM_CHANNELS; b++) {
			bool down = params[WAVE_PARAM + b].getValue() > 0.f;
			if (down && !buttonHeld[b]) {
				holdTime[b] = 0.f;
				holdFired[b] = false;
			}
			if (down) {
				holdTime[b] += dt;
				if (!holdFired[b] && holdTime[b] >= HOLD_SECONDS) {
					holdFired[b] = true;
					onLongPress(b);
				}
			}
			if (!down && buttonHeld[b] && !holdFired[b])
				onShortPress(b);
			buttonHeld[b] = down;
		}
	}

	void process(const ProcessArgs& args) override {
		processButtons(args.sampleTime);

		bool seqPlaying[NUM_CHANNELS];
		bool gateOn[NUM_CHANNELS];
		float pitch[NUM_CHANNELS];
		float pwmCv[NUM_CHANNELS];

		for (int c = 0; c < NUM_CHANNELS; c++) {
			// Gate: a binary VCA, or the sequencer clock.
			int gateIn = normalledInput(GATE_INPUT, c);
			bool clocked = false;
			if (gateIn >= 0) {
				clocked = gateTrigger[c].process(inputs[gateIn].getVoltage(), GATE_LOW, GATE_HIGH);
			}
			seqPlaying[c] = seqOn[c] && seqLen[c] > 0 && !(mode == MODE_RECORD && selected == c);
			if (seqPlaying[c]) {
				if (clocked)
					seqStep[c] = (seqStep[c] + 1) % seqLen[c];
				if (seqStep[c] >= seqLen[c])
					seqStep[c] = 0;
				gateOn[c] = true;
			}
			else {
				gateOn[c] = gateIn < 0 || gateTrigger[c].isHigh();
			}

			float p = currentKnobPitch(c);
			if (seqPlaying[c])
				p += seq[c][seqStep[c]];
			if (quantize[c])
				p = std::round(p * 12.f) / 12.f;

			// MOD: FM, or the pulse width in PWM mode on channels 1-3.
			float mod = inputs[MOD_INPUT + c].getVoltage();
			pwmCv[c] = 0.f;
			if (c < 3 && wave[c] == PWM_WAVE)
				pwmCv[c] = mod;
			else
				p += mod;
			pitch[c] = p;
		}

		float maxFreq = args.sampleRate * 0.45f;
		float out[NUM_CHANNELS];
		for (int c = 0; c < NUM_CHANNELS; c++) {
			float freq = clamp(dsp::FREQ_C4 * dsp::exp2_taylor5(clamp(pitch[c], -8.f, 8.f)), 1.f, maxFreq);
			float dt = freq * args.sampleTime;
			if (c < 3) {
				float width = wave[c] == PWM_WAVE
					? 0.5f + 0.47f * clamp(pwmCv[c] / 5.f, 0.f, 1.f)
					: PULSE_WIDTHS[wave[c]];
				float syncTau = -1.f;
				if (c == 1 && params[SYNC12_PARAM].getValue() > 0.f)
					syncTau = pulse[0].wrapTau;
				out[c] = pulse[c].process(dt, width, syncTau);
			}
			else {
				out[c] = osc4.process(dt, wave[c]);
			}
		}

		// Ring modulation: the product of two square waves, as the hardware's XOR gate gives.
		float ring2 = params[RING12_PARAM].getValue() > 0.f ? out[0] : 1.f;
		float ring3 = params[RING13_PARAM].getValue() > 0.f ? out[0] : 1.f;
		out[1] *= ring2;
		out[2] *= ring3;

		float mix = 0.f;
		for (int c = 0; c < NUM_CHANNELS; c++) {
			float v = gateOn[c] ? OUT_VOLTS * out[c] : 0.f;
			outputs[OUT_OUTPUT + c].setVoltage(v);
			if (!outputs[OUT_OUTPUT + c].isConnected())
				mix += params[LEVEL_PARAM + c].getValue() * v;
		}
		outputs[MIX_OUTPUT].setVoltage(0.5f * mix);

		blinkPhase += args.sampleTime * 4.f;
		if (blinkPhase >= 1.f)
			blinkPhase -= 1.f;
		if (lightDivider.process())
			updateLights(gateOn, seqPlaying);
	}

	void updateLights(const bool* gateOn, const bool* seqPlaying) {
		float led[NUM_CHANNELS] = {};
		bool blink = blinkPhase < 0.5f;
		if (mode == MODE_SETTINGS) {
			led[0] = quantize[selected];
			led[1] = seqOn[selected];
			led[2] = blink;
			led[3] = blink;
		}
		else if (mode == MODE_RECORD) {
			led[recStep % 4] = 1.f;
		}
		else {
			for (int c = 0; c < NUM_CHANNELS; c++) {
				int gateIn = normalledInput(GATE_INPUT, c);
				led[c] = seqPlaying[c] ? (gateIn >= 0 && gateTrigger[c].isHigh()) : gateOn[c];
			}
		}
		for (int c = 0; c < NUM_CHANNELS; c++)
			lights[CHANNEL_LIGHT + c].setBrightness(led[c]);
	}

	json_t* dataToJson() override {
		json_t* root = json_object();
		json_t* chans = json_array();
		for (int c = 0; c < NUM_CHANNELS; c++) {
			json_t* ch = json_object();
			json_object_set_new(ch, "wave", json_integer(wave[c]));
			json_object_set_new(ch, "quantize", json_boolean(quantize[c]));
			json_object_set_new(ch, "sequencer", json_boolean(seqOn[c]));
			json_t* steps = json_array();
			for (int s = 0; s < seqLen[c]; s++)
				json_array_append_new(steps, json_real(seq[c][s]));
			json_object_set_new(ch, "sequence", steps);
			json_array_append_new(chans, ch);
		}
		json_object_set_new(root, "channels", chans);
		return root;
	}

	void dataFromJson(json_t* root) override {
		json_t* chans = json_object_get(root, "channels");
		if (!chans)
			return;
		for (int c = 0; c < NUM_CHANNELS && c < (int) json_array_size(chans); c++) {
			json_t* ch = json_array_get(chans, c);
			if (json_t* j = json_object_get(ch, "wave"))
				wave[c] = clamp((int) json_integer_value(j), 0, NUM_WAVES - 1);
			if (json_t* j = json_object_get(ch, "quantize"))
				quantize[c] = json_boolean_value(j);
			if (json_t* j = json_object_get(ch, "sequencer"))
				seqOn[c] = json_boolean_value(j);
			if (json_t* steps = json_object_get(ch, "sequence")) {
				seqLen[c] = std::min((int) json_array_size(steps), MAX_STEPS);
				for (int s = 0; s < seqLen[c]; s++)
					seq[c][s] = json_number_value(json_array_get(steps, s));
			}
			seqStep[c] = 0;
		}
	}
};


/** Shows a channel's waveform, or what the channel is doing in settings and record mode. */
struct WaveDisplay : TransparentWidget {
	EvansHowl* module;
	int channel;

	WaveDisplay(Vec centerMm, EvansHowl* module, int channel) {
		this->module = module;
		this->channel = channel;
		box.size = mm2px(Vec(15.f, 4.6f));
		box.pos = mm2px(centerMm).minus(box.size.div(2));
	}

	void draw(const DrawArgs& args) override {
		std::shared_ptr<window::Font> font = loadPanelFont();
		if (!font || font->handle < 0)
			return;
		std::string text;
		bool highlight = false;
		int wave = module ? module->wave[channel] : 0;
		text = channel < 3 ? PULSE_NAMES[wave] : WAVE4_NAMES[wave];
		if (module && module->mode != EvansHowl::MODE_PLAY && module->selected == channel) {
			highlight = true;
			text = module->mode == EvansHowl::MODE_SETTINGS ? "SETTINGS" : string::f("REC %d", module->recStep + 1);
		}
		else if (module && module->seqOn[channel] && module->seqLen[channel] > 0) {
			text += string::f(" %d/%d", module->seqStep[channel] + 1, module->seqLen[channel]);
		}

		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0, 0, box.size.x, box.size.y, 2.f);
		nvgFillColor(args.vg, highlight ? COLOR_BLUE_DARK : nvgRGB(0x26, 0x26, 0x26));
		nvgFill(args.vg);
		nvgFontFaceId(args.vg, font->handle);
		nvgFontSize(args.vg, 9.f);
		nvgFillColor(args.vg, COLOR_TEXT);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgText(args.vg, box.size.x / 2, box.size.y / 2, text.c_str(), NULL);
	}
};


struct EvansHowlWidget : ModuleWidget {
	void label(float xMm, float yMm, std::string text, float size = LABEL_SIZE) {
		addPanelArt(this, new PanelLabel(Vec(xMm, yMm), text, size));
	}

	EvansHowlWidget(EvansHowl* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/EvansHowl.svg")));
		addScrews(this);

		label(50.8f, 6.5f, "EVAN'S HOWL", TITLE_SIZE);

		const float xGate = 13.f, xVoct = 24.f, xMod = 35.f, xFreq = 48.f, xWave = 61.f, xLevel = 75.f, xOut = 90.f;
		const float headerY = 16.f;
		label(xGate, headerY, "GATE");
		label(xVoct, headerY, "V/OCT");
		label(xMod, headerY, "MOD");
		label(xFreq, headerY, "FREQ");
		label(xWave, headerY, "WAVE");
		label(xLevel, headerY, "LEVEL");
		label(xOut, headerY, "OUT");

		const float rowY[NUM_CHANNELS] = {27.f, 49.f, 71.f, 93.f};
		for (int c = 0; c < NUM_CHANNELS; c++) {
			float y = rowY[c];
			label(5.5f, y, string::f("%d", c + 1), TITLE_SIZE);
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xGate, y)), module, EvansHowl::GATE_INPUT + c));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xVoct, y)), module, EvansHowl::VOCT_INPUT + c));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(xMod, y)), module, EvansHowl::MOD_INPUT + c));
			addParam(createParamCentered<MediumKnob>(mm2px(Vec(xFreq, y)), module, EvansHowl::FREQ_PARAM + c));
			addParam(createParamCentered<VCVButton>(mm2px(Vec(xWave, y - 1.5f)), module, EvansHowl::WAVE_PARAM + c));
			addChild(createLightCentered<SmallLight<BrightBlueLight>>(mm2px(Vec(xWave + 5.f, y - 5.f)), module, EvansHowl::CHANNEL_LIGHT + c));
			addChild(new WaveDisplay(Vec(xWave, y + 5.5f), module, c));
			addParam(createParamCentered<SmallKnob>(mm2px(Vec(xLevel, y)), module, EvansHowl::LEVEL_PARAM + c));
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(xOut, y)), module, EvansHowl::OUT_OUTPUT + c));
		}

		// Cross-modulation switches and the mix output.
		const float switchY = 117.f, switchLabelY = 108.f;
		const float xSw[3] = {15.f, 31.f, 47.f};
		const char* swTop[3] = {"SYNC", "RING", "RING"};
		const char* swBottom[3] = {"1>2", "1>2", "1>3"};
		for (int i = 0; i < 3; i++) {
			label(xSw[i], switchLabelY, swTop[i], 9.f);
			label(xSw[i], switchLabelY + 3.5f, swBottom[i], 9.f);
			addParam(createParamCentered<CKSS>(mm2px(Vec(xSw[i], switchY)), module, EvansHowl::SYNC12_PARAM + i));
		}
		label(xOut, switchLabelY, "MIX");
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(xOut, switchY)), module, EvansHowl::MIX_OUTPUT));
#ifndef METAMODULE
		stripForPanelBaking(this);
#endif
	}

	void appendContextMenu(Menu* menu) override {
		EvansHowl* module = getModule<EvansHowl>();
		menu->addChild(new MenuSeparator);
		for (int c = 0; c < NUM_CHANNELS; c++) {
			menu->addChild(createSubmenuItem(string::f("Channel %d", c + 1), "", [=](Menu* menu) {
				std::vector<std::string> names;
				for (int w = 0; w < NUM_WAVES; w++)
					names.push_back(c < 3 ? PULSE_NAMES[w] : WAVE4_NAMES[w]);
				menu->addChild(createIndexSubmenuItem("Waveform", names,
					[=]() { return module->wave[c]; },
					[=](size_t w) { module->wave[c] = w; }));
				menu->addChild(createBoolPtrMenuItem("Quantize to semitones", "", &module->quantize[c]));
				menu->addChild(createBoolMenuItem("Sequencer", "",
					[=]() { return module->seqOn[c]; },
					[=](bool on) { module->seqOn[c] = on; module->seqStep[c] = 0; }));
				menu->addChild(createMenuItem("Clear sequence", string::f("%d steps", module->seqLen[c]),
					[=]() { module->clearSequence(c); }));
			}));
		}
	}
};


Model* modelEvansHowl = createModel<EvansHowl, EvansHowlWidget>("EvansHowl");
