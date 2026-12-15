#pragma once
#ifdef SSPS2_GPU_GUARD
void GuardFrame(unsigned frame,long sector);
void GuardStage(const char* name,unsigned bit=0,unsigned words=0);
void GuardPresented();
[[noreturn]] void GuardStop(const char* reason);
#else
inline void GuardFrame(unsigned,long) {}
inline void GuardStage(const char*,unsigned=0,unsigned=0) {}
inline void GuardPresented() {}
#endif
