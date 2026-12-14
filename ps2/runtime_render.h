#pragma once

class CWorld;
class CGame;

void RenderLoadedWorld(CWorld& world);
extern bool ps2CombatPacing;
extern bool ps2CombatAudio;
bool PlayLoadedSession(CGame& game);
