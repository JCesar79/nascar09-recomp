// nascar09 - ReXGlue Recompiled Project

#include <rex/app/title_app.h>

#include "generated/default/nascar09_init.h"

class Nascar09App : public rex::app::TitleApp {
 public:
  Nascar09App() : TitleApp("nascar09", GetRecompiledModule()) {}
};

REX_TITLE_APP(Nascar09App)
