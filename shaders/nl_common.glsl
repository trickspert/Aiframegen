// Aero Neural Look buffers (mirrors core/src/neural_look.cpp). nl[] holds the
// trained weights followed by scratch space for activations and the grid.
layout(std430, set = 0, binding = 9) buffer NlBuf { float nl[]; };
