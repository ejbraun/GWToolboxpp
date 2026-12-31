#pragma once

#include <memory>

struct IDirect3DTexture9;

using GwTexture = std::shared_ptr<IDirect3DTexture9*>;

inline GwTexture UnownedTexture(IDirect3DTexture9** slot) { return {GwTexture(), slot}; }
