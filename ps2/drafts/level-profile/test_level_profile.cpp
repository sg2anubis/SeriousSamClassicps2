// DRAFT test: g++ -std=c++17 -Wall -Wextra -Werror test_level_profile.cpp && ./a.out
#include "level_profile.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

int main() {
  std::ifstream in("LEVELS.TXT");
  std::stringstream buffer;
  buffer << in.rdbuf();
  const std::string text = buffer.str();
  static ps2level::LevelProfile hat, karnak, missing;
  const char* error = nullptr;
  assert(ps2level::ParseLevelProfile(text.data(), text.size(), "levels\\01_hatshepsut.wld", hat, &error));
  assert(hat.found);
  assert(hat.templeSectors.count == 10 && hat.templeSectors.Contains(33) && !hat.templeSectors.Contains(54));
  assert(hat.openingSounds.count == 23 && hat.extraSounds.count == 8);
  assert(hat.openingSounds.Contains("sounds/player/walkl.wav"));
  assert(hat.paletteTextures.count == 25 && hat.cutoutTextures.count == 3);
  assert(hat.rampEntity == 14 && hat.rampSector == 54);
  assert(hat.prewarmPackEntries.count == 23 && hat.prewarmPackEntries.items[0] == 9);
  assert(hat.prewarmApproachSector == 9 && hat.prewarmTriggerSector == 33);
  assert(hat.hasPool && hat.poolReleaseZ == -381.0f);
  assert(ps2level::ParseLevelProfile(text.data(), text.size(), "Levels/12_Karnak.wld", karnak, &error));
  assert(karnak.found && karnak.templeSectors.count == 0 && !karnak.hasPool && karnak.openingSounds.count == 6);
  assert(ps2level::ParseLevelProfile(text.data(), text.size(), "Levels/02_SandCanyon.wld", missing, &error));
  assert(!missing.found);
  const char bad[] = "[L.wld]\ntemple_sectors = 1 x\n";
  static ps2level::LevelProfile broken;
  assert(!ps2level::ParseLevelProfile(bad, sizeof(bad) - 1, "L.wld", broken, &error));
  assert(std::string(error) == "temple_sectors");
  for (const char* key : {"ramp = x 54 t.tex", "ramp = 1 2x t.tex", "pool = nan 1 2 3 4",
                          "pool = 1.5 1 2 3 4", "temple_sectors = 2147483648"}) {
    const auto input = std::string("[L.wld]\n") + key;
    assert(!ps2level::ParseLevelProfile(input.data(), input.size(), "L.wld", broken, &error));
  }
  std::printf("level_profile: all checks passed (%zu bytes of path storage used)\n", hat.used);
  return 0;
}
