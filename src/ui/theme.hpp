// theme.hpp - the program's colours.
#pragma once

enum class Theme {
    Dark,
    Light
};

// For the whole program, also windows that are open.
void applyTheme(Theme theme);
