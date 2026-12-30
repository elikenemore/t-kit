#pragma once
// Only for Lua, which asks how much of the stack is left. tools/screens.cpp says where it ends
#ifdef __cplusplus
extern "C"
#endif
char* pxTaskGetStackStart(void*);
