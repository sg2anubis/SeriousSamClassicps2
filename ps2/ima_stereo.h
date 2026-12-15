#pragma once
// Microsoft IMA stereo WAV blocks contain four left then four right bytes.
// One independent predictor pair per disc sector allows random access.
inline int IMAValue(int& sample,int& index,unsigned nibble)
{
  static const int steps[] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,
    88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,
    544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,
    2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,
    9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
  static const int delta[]={-1,-1,-1,-1,2,4,6,8};
  int step=steps[index], diff=step>>3;
  if (nibble&1) diff+=step>>2;
  if (nibble&2) diff+=step>>1;
  if (nibble&4) diff+=step;
  sample+=(nibble&8)?-diff:diff;
  index+=delta[nibble&7];
  if (index<0) index=0;
  if (index>88) index=88;
  if (sample>32767) sample=32767;
  if (sample< -32768) sample=-32768;
  return sample;
}
inline void IMAStereo(const unsigned char* block, unsigned frame, int* sample,int* index,short* out)
{
  for (unsigned c=0;c<2;++c) {
    if (frame==0) {
      const auto* p=block+c*4;
      sample[c]=short(p[0]|(p[1]<<8));
      index[c]=p[2]>88?88:p[2];
      out[c]=short(sample[c]);
    } else {
      unsigned n=frame-1;
      unsigned b=block[8+(n/8)*8+c*4+(n%8)/2];
      out[c]=short(IMAValue(sample[c],index[c],(b>>((n&1)*4))&15));
    }
  }
}
