#pragma once
#include <rack.hpp>


using namespace rack;

// Declare the Plugin, defined in plugin.cpp
extern Plugin* pluginInstance;

// Declare each Model, defined in each module source file
extern Model* modelQuantizerSequencer4;
extern Model* modelQuantizerSequencer;
extern Model* modelQuantizerSequencer16;
extern Model* modelVibraLFO;
extern Model* modelBlooth;
extern Model* modelGoBetween;
extern Model* modelEvansHowl;
extern Model* modelLonghand;
extern Model* modelShorthand;
#ifdef METAMODULE
extern Model* modelEvansHowlKnobs;
#endif
