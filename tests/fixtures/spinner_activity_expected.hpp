// Copyright (c) 2026 Ben Gordon.
// SPDX-License-Identifier: MIT
// Uncompressed pinned expected data; permission notice: vendor/cli-kit/LICENSE.txt.
#pragma once

#include <portals/spinner.hpp>

namespace activityExpected {
struct Sequence {
  std::string_view name;
  portals::SchedulerTime interval;
  std::string_view frames;
};

inline constexpr std::array<Sequence, 34> SEQUENCES{{
  {"thinking", 200, "◌\n○\n◎\n◉\n◉\n◎\n○\n◌"},
  {"searching", 100, "●···\n·●··\n··●·\n···●\n···●\n··●·\n·●··\n●···"},
  {"reading", 200, "▬╍╍╍\n╍▬╍╍\n╍╍▬╍\n╍╍╍▬\n╍╍╍╍"},
  {"writing", 100, "█   \n█   \n▪█  \n▪█  \n▪▪█ \n▪▪█ \n▪▪▪█\n▪▪▪█\n▪▪▪ \n▪▪▪ \n▪▪▪ \n▪▪▪ \n▪▪▪█\n▪▪▪█\n▪▪▪█\n▪▪▪█"},
  {"installing", 100, "▁▁▁▁\n▔▁▁▁\n▀▁▁▁\n▄▁▁▁\n▄▔▁▁\n▄▀▁▁\n▄▄▁▁\n▄▄▔▁\n▄▄▀▁\n▄▄▄▁\n▄▄▄▔\n▄▄▄▀\n▄▄▄▄\n▄▄▄▄\n▄▄▄▄\n▄▄▄▄"},
  {"compiling", 100, "▌  ▐\n▌  ▐\n▌  ▐\n▐  ▌\n ▌▐ \n ▐▌ \n ▐▌ \n ▐▌ "},
  {"runningTests", 200, "○○○○\n○○○○\n○●○○\n○●○●\n●●○●\n●●●●\n●●●●\n●●●●"},
  {"retrying", 100, "●··▕\n●··▕\n●··▕\n●··▕\n●··▕\n●··▕\n·●·▕\n··●▕\n··●▐\n··●▐\n··●▕\n··●▕\n··●▕\n··●▕\n··●▕\n··●▕"},
  {"thinkingDeeper", 400, "◐\n◓\n◑\n◒"},
  {"waitingForYou", 500, "◉\n○"},
  {"deploying", 100,
   "▁▁▁\n▁▁▁\n▂▁▁\n▃▁▁\n▄▁▁\n▅▂▁\n▆▃▁\n▇▄▁\n█▅▂\n▀▆▃\n▔▇▄\n █▅\n▁▀▆\n▁▔▇\n▁ █\n▁▁▀\n▁▁▔\n▁▁ \n▁▁▁\n▁▁▁"},
  {"planning", 100, "⠋\n⠙\n⠹\n⠸\n⠼\n⠴\n⠦\n⠧\n⠇\n⠏"},
  {"randomSelection", 100,
   "○○○●\n○○●○\n○●○○\n○○●○\n○○○●\n○○●○\n●○○○\n○●○○\n○○○●\n○○○●\n○●○○\n○●○○\n○○○●\n○○○●\n○○●○\n○○●○\n●○○○\n●○○○\n●○○○\n○"
   "●○○\n○●○○\n○●○○\n○○●○\n○○●○\n○○●○\n○○●○\n○○●○\n○○●○\n··●·\n··●·\n··●·\n··●·\n··●·\n··●·\n··●·\n··●·\n··●·\n··●·\n··"
   "●·\n··●·\n●○○○\n○○●○\n○○○●\n○○●○\n○●○○\n●○○○\n○○○●\n○●○○\n○○●○\n○○●○\n○●○○\n○●○○\n●○○○\n●○○○\n○●○○\n○●○○\n●○○○\n●○○"
   "○\n●○○○\n○○●○\n○○●○\n○○●○\n●○○○\n●○○○\n●○○○\n●○○○\n●○○○\n●○○○\n●···\n●···\n●···\n●···\n●···\n●···\n●···\n●···\n●···"
   "\n●···\n●···\n●···"},
  {"streaming", 100, "▁▃▅▇\n▃▅▇█\n▅▇█▇\n▇█▇▅\n█▇▅▃\n▇▅▃▁\n▅▃▁▃\n▃▁▃▅"},
  {"spinningUp", 100, "|\n/\n-\n\\"},
  {"undoing", 100, "···◀\n··◀◀\n·◀◀·\n◀◀··\n◀···"},
  {"handingOff", 100,
   "◉···\n◉···\n◉···\n◉›··\n◉·›·\n◉··›\n◉··●\n◉›·●\n◉·›●\n◉·●●\n◉›●●\n◉●●●\n◉●●●\n◉●●●\n◉●●●\n◉●●●\n◉●●●\n◉●●●\n◉●●●\n◉"
   "●●●"},
  {"compacting", 100,
   "░░░░\n░░░░\n░░░░\n░░░░\n░░░░\n▒░░ \n▒░░ \n▒▒  \n▒▒  \n▓░  \n▓░  \n█   \n█   \n█   \n█   \n█   \n█   \n█   \n█   "
   "\n█   "},
  {"reviewing", 200, "····\n✔···\n✔✔··\n✔✔✘·\n✔✔✘✔\n✔✔✘✔\n✔✔✘✔\n✔✔✘✔\n✔✔✘✔\n····"},
  {"connecting", 100, "●──○\n○•─○\n○─•○\n○──●\n○──●\n○─•○\n○•─○\n●──○"},
  {"findingTheBug", 100,
   "████\n████\n████\n██··\n██··\n██··\n·█··\n·█··\n·█··\n·▐··\n·▐··\n·▐··\n·▐··\n·▐··\n·▐··\n·▐··\n·▐··\n·▐··\n·▐··\n·"
   "▐··"},
  {"rateLimited", 500, "◷\n◶\n◵\n◴"},
  {"delegating", 100,
   " ●  \n ●  \n ●  \n•●• \n●●● \n○●● \n●○● \n●●○ \n○●● \n●○● \n●●○ \n○●● \n●○● \n●●○ \n●●● \n●●● \n•●• \n ●  \n ●  \n "
   "●  "},
  {"callingTools", 100,
   "▁▁▁▁\n▂▁▂▁\n▃▂▄▂\n▄▃▅▂\n▅▄▇▃\n▆▄█▄\n▇▅█▄\n█▆█▅\n█▇█▅\n█▇█▆\n███▇\n███▇\n████\n████\n████\n████"},
  {"askingToRun", 500, "y/n▌\ny/n "},
  {"clicking", 100, "▶   \n▶   \n ▶  \n ▶  \n  ▶ \n  ▶ \n   ▶\n   ▶\n   ◉\n   ◉\n   ○\n   ○\n   ◉\n   ◉\n    \n    "},
  {"remembering", 100, "●  □\n●  □\n ● □\n ● □\n  ●□\n  ●□\n   ■\n   ■\n   ■\n   □"},
  {"fixingConflicts", 200, "<<<<\n<<<<\n====\n====\n>>>>\n>>>>\n    \n    "},
  {"sleeping", 500, "z   \nzZ  \nzZz \n    "},
  {"spending", 500, "$   \n$$  \n$$$ \n$$$$"},
  {"goingInCircles", 200, "→\n↓\n←\n↑"},
  {"doubleChecking", 200, "○\n◔\n◑\n◕\n●\n●\n✔\n✔"},
  {"listening", 100, "▁▃▁ \n▂▅▂ \n▃▇▃ \n▅█▅ \n▃▇▃ \n▂▅▂ \n▁▃▁ \n▁▂▁ "},
  {"done", 1000, "✔"},
}};
} // namespace activityExpected
