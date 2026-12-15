#pragma once
void HeapStart(bool enable);
void HeapFrame();
void HeapSample(const char* event,long sector,bool report);
void HeapContext(unsigned frame,long sector);
