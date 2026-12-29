#pragma once
#ifndef MYLO_ORDINARY_REGISTERED_PROFILE
#define MYLO_ORDINARY_REGISTERED_PROFILE 0
#endif
namespace mylo::hwtest {
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
bool registeredCheckpoint(const char* phase);
#else
inline bool registeredCheckpoint(const char*){return true;}
#endif
}
