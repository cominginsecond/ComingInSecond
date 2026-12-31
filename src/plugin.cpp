#include "plugin.hpp"


Plugin* pluginInstance;


void init(Plugin* p) {
	pluginInstance = p;

	// Add modules here
	p->addModel(modelQuantizerSequencer4);
	p->addModel(modelQuantizerSequencer);
	p->addModel(modelQuantizerSequencer16);
	p->addModel(modelVibraLFO);
	p->addModel(modelBlooth);
	p->addModel(modelGoBetween);
	p->addModel(modelEvansHowl);
#ifndef METAMODULE
	p->addModel(modelLonghand);
#endif
	p->addModel(modelShorthand);
#ifdef METAMODULE
	p->addModel(modelEvansHowlKnobs);
#endif
}
