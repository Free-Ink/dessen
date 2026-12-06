// The runner's version: what `dessen --version` prints, what the Dessen CLI
// names (`dsn --version` gives `dsn 0.1.0 (dessen 0.1.0)`, the dessen it
// compiled in), and what an app's screen-test goldens record
// (golden/<app>/version, written by `dsn test`). It stands for the renderer
// and the fonts as much as for the runner, so a change that draws differently
// changes it, and a golden drawn by another version says so instead of
// failing on pixels alone.
#pragma once

#define DESSEN_RUNNER_VERSION "0.1.0"
