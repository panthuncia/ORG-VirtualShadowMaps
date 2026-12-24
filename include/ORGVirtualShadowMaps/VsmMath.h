#pragma once

// DirectXMath, for this library's headers and sources: include this instead of <DirectXMath.h>.
// Off Windows, DirectXMath brings DirectX-Headers' sal.h, which defines __valid. libstdc++ uses that as a name in the headers
// below and in what they include, so they have to come first.
#include <chrono>
#include <functional>

#include <DirectXMath.h>
