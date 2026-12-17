#pragma once
#include "../sampler/library.h"
#include "../sampler/performance.h"
namespace SamplerLibrary {
void invalidate();const Catalog& catalog();const Catalog& directory();bool refreshFolder(unsigned folder);void acceptPage(unsigned first,const uint8_t* bytes);
bool refresh();bool select(unsigned source);void service();void cancel();
bool busy();bool loading();const char* notice();unsigned selected();void noteSelection(unsigned source);bool restorePerformance();
// Applies the instrument's stored performance once it has been read (`read` false: the read failed).
bool acceptPerformance(bool read,const Sampler::PatchPerformance& stored);
bool confirmPreview();
void notePath(const uint8_t* bytes,unsigned length);
void rememberSelection(unsigned source);
}
