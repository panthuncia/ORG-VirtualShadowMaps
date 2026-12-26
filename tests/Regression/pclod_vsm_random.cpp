// Review 2026-12-26 round 4, area pclod: the virtual shadow map's CPU arithmetic (VsmLayout.h, VsmLightDirection.h).
//
//   pclod_vsm_random <property> [seed] [count]
//
//   atlas      a resolution configuration has a place in its atlas for every page it counts, inside the backing texture
//   lighthold  held shadow directions follow a turning light within the step, and stay still in between
//
// Exit code: 0 pass, 1 bug, 2 broken control or setup. CPU only.

#include <ORGVirtualShadowMaps/VsmLayout.h>
#include <ORGVirtualShadowMaps/VsmLightDirection.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

namespace {
using namespace org::vsm;
using DirectX::XMFLOAT3;

constexpr int kPass = 0, kBug = 1, kBroken = 2;
constexpr int kMaxFailures = 10;
constexpr double kDegree = 3.14159265358979323846 / 180.0;

struct Random {
	uint64_t state;
	explicit Random(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull) {}
	uint64_t Next()
	{
		state += 0x9E3779B97F4A7C15ull;
		uint64_t z = state;
		z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
		z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
		return z ^ (z >> 31u);
	}
	uint32_t Below(uint32_t n) { return n == 0u ? 0u : static_cast<uint32_t>(Next() % n); }
	double Unit() { return static_cast<double>(Next() >> 11u) / 9007199254740992.0; }
	bool Chance(uint32_t percent) { return Below(100u) < percent; }
};

// A value next to a limit of the layout, or any.
uint32_t Near(Random& random)
{
	constexpr uint32_t kLimits[] = { 0u, 32u, 64u, 128u, 1024u, 4096u, 8192u, 16384u, 32768u, 65536u };
	if (random.Chance(20)) return static_cast<uint32_t>(random.Next());
	if (random.Chance(5)) return ~0u - random.Below(3u);
	const uint32_t limit = kLimits[random.Below(static_cast<uint32_t>(std::size(kLimits)))], by = random.Below(3u);
	return random.Chance(50) ? limit + by : limit - std::min(limit, by);
}

// Contract (VsmLayout.h): the backing is 4096, 8192 or 16384 texels wide, the page count is cut to what it holds, and the atlas is
// pagesWide x pagesHigh pages. A page is at (index % wide, index / wide) in the shaders.
std::string CaseAtlas(uint64_t seed, std::string& text)
{
	Random random(seed);
	const uint32_t backing = Near(random), wanted = Near(random), resolution = Near(random);
	text = "backing " + std::to_string(backing) + ", " + std::to_string(wanted) + " pages, virtual resolution " + std::to_string(resolution);
	const VsmResolutionConfig config = VsmBuildResolutionConfig(resolution, wanted, 0.5f, backing);
	const uint32_t texels = backing <= 4096u ? 4096u : backing <= 8192u ? 8192u : 16384u; // the smallest that holds the request, or the largest
	const uint64_t axis = texels / 128u, pages = std::min<uint64_t>(wanted, axis * axis);
	if (config.maxPhysicalPages != pages) return std::to_string(pages) + " physical pages, got " + std::to_string(config.maxPhysicalPages);
	const uint64_t wide = config.physicalAtlasPagesWide, high = config.physicalAtlasPagesHigh;
	if (wide > axis || high > axis) return "an atlas of at most " + std::to_string(axis) + " pages a side, got " + std::to_string(wide) + " x " + std::to_string(high);
	if (wide * high < pages) return "a place for every page, got " + std::to_string(wide) + " x " + std::to_string(high) + " for " + std::to_string(pages);
	if (pages != 0u && (high - 1u) * wide >= pages) return "no empty row, got " + std::to_string(wide) + " x " + std::to_string(high) + " for " + std::to_string(pages);
	if (pages == 0u && (wide != 0u || high != 0u)) return "no atlas for no pages, got one";
	if (config.maxAllocationRequests > config.maxPhysicalPages || (pages != 0u && config.maxAllocationRequests == 0u)) return "allocation requests for the pages there are, got " + std::to_string(config.maxAllocationRequests);
	if (config.pageTableResolution * VsmPhysicalPageSize != config.virtualResolution || config.virtualResolution != VsmFixedVirtualResolution) return "the fixed virtual resolution in whole pages, got " + std::to_string(config.virtualResolution);
	// The helpers that take a page count alone agree with the configuration.
	if (VsmPhysicalAtlasPagesWideFromPhysicalPageCount(wanted, backing) != wide || VsmPhysicalAtlasPagesHighFromPhysicalPageCount(wanted, backing) != high) return "one atlas size from every helper, got two";
	const uint64_t bits = uint64_t{ VsmDirtyWordCount(config.maxPhysicalPages) } * 32u;
	if (bits < pages || bits >= pages + 32u) return "a dirty bit for each page and no spare word, got " + std::to_string(bits) + " bits";
	const uint32_t table = random.Below(200u);
	const uint32_t blocks = VsmBlockCountPerAxis(table) * VsmBlockPagesPerAxis;
	if (blocks < table || blocks >= table + VsmBlockPagesPerAxis) return "blocks that cover " + std::to_string(table) + " pages and no more, got " + std::to_string(blocks);
	return {};
}

double Angle(const XMFLOAT3& a, const XMFLOAT3& b)
{
	// From the chord between the unit vectors: another way than the header's, and as good for small angles.
	const double la = std::sqrt(double(a.x) * a.x + double(a.y) * a.y + double(a.z) * a.z), lb = std::sqrt(double(b.x) * b.x + double(b.y) * b.y + double(b.z) * b.z);
	const double x = a.x / la - b.x / lb, y = a.y / la - b.y / lb, z = a.z / la - b.z / lb;
	return 2.0 * std::asin(std::min(1.0, 0.5 * std::sqrt(x * x + y * y + z * z)));
}

bool Same(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

// Contract: "the shadows never lag the light by the step or more, and the lag does not accumulate"; the direction is "the one held, or
// the light's true direction"; "a step of 0 (or less, or no number) follows the light exactly"; steps are capped at kMaxLightStepDegrees.
// The cache, which remembers what its pages were rendered from, asks for new ones exactly when that differs from the held direction.
std::string CaseLightHold(uint64_t seed, std::string& text)
{
	Random random(seed);
	constexpr float kSteps[] = { 0.0f, -1.0f, 0.01f, 0.25f, 1.0f, 10.0f, 45.0f };
	const float step = random.Chance(5) ? std::numeric_limits<float>::quiet_NaN() : kSteps[random.Below(static_cast<uint32_t>(std::size(kSteps)))];
	const double limit = step > 0.0f ? std::min(double(step), double(kMaxLightStepDegrees)) * kDegree : 0.0;
	ShadowDirectionHold hold;
	CachedPagesDirection cache;
	XMFLOAT3 previous{}, rendered{};
	double azimuth = random.Unit() * 6.28, height = random.Unit() * 3.1;
	const double speed = kDegree * (random.Chance(50) ? 0.001 : 0.3);
	bool first = true;
	for (uint32_t frame = 0; frame < 300u; ++frame) {
		if (random.Chance(2)) azimuth = random.Unit() * 6.28, height = random.Unit() * 3.1; // a jump
		else if (random.Chance(80)) azimuth += speed * random.Unit(), height += speed * (random.Unit() - 0.3);
		const double length = random.Chance(50) ? 1.0 : 0.01 + 50.0 * random.Unit(); // "of any length"
		const XMFLOAT3 light{ static_cast<float>(length * std::cos(azimuth) * std::sin(height)), static_cast<float>(length * std::cos(height)), static_cast<float>(length * std::sin(azimuth) * std::sin(height)) };
		text = "step " + std::to_string(step) + ", frame " + std::to_string(frame);
		const XMFLOAT3 held = HoldShadowDirection(hold, light, step);
		if (!Same(held, hold.direction) || !hold.valid) return "the direction returned to be the one held, got another";
		if (!Same(held, light)) {
			if (first || !Same(held, previous)) return "the direction held before or the light's, got a third";
			if (limit == 0.0) return "the light's direction without a step, got the held one";
			if (const double lag = Angle(held, light); lag > limit * 1.001 + 1.0e-6) return "a lag under " + std::to_string(limit / kDegree) + " degrees, got " + std::to_string(lag / kDegree);
		} else if (!first && !Same(held, previous)) {
			if (const double turn = Angle(previous, light); turn < limit * 0.999 - 1.0e-6) return "no change under the step, got one after " + std::to_string(turn / kDegree) + " degrees";
		}
		const bool reset = random.Chance(3);
		const bool changed = cache.Changed(held);
		if (first && changed) return "an empty cache to have no direction to differ from, got a change";
		if (!first) {
			const double off = Angle(rendered, held);
			if (off > 1.2e-5 && !changed) return "new pages asked for when their direction is " + std::to_string(off) + " radians off, got the old kept";
			if (off < 0.8e-5 && changed) return "the pages kept while their direction is " + std::to_string(off) + " radians off, got new ones asked for";
		}
		// The setup pass starts the cache over when it changed, or for reasons of its own.
		cache.FrameSetUp(held, changed || reset);
		if (first || changed || reset) rendered = held;
		previous = held;
		first = false;
	}
	return {};
}

struct Property {
	const char* name;
	std::string (*run)(uint64_t seed, std::string& text);
	uint32_t count;
};

constexpr Property kProperties[] = { { "atlas", &CaseAtlas, 200000u }, { "lighthold", &CaseLightHold, 5000u } };

} // namespace

int main(int argc, char** argv)
{
	const std::string_view name = argc > 1 ? argv[1] : "";
	const auto property = std::find_if(std::begin(kProperties), std::end(kProperties), [&](const Property& p) { return name == p.name; });
	if (property == std::end(kProperties)) {
		std::puts("usage: pclod_vsm_random atlas|lighthold [seed] [count]");
		return kBroken;
	}
	const uint64_t firstSeed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1000u;
	const uint32_t count = argc > 3 ? static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 10)) : property->count;
	if (std::fabs(Angle({ 1.0f, 0.0f, 0.0f }, { 0.0f, 3.0f, 0.0f }) - 90.0 * kDegree) > 1.0e-6 || std::fabs(Angle({ 1.0f, 0.0f, 0.0f }, { 2.0f, 2.0e-5f, 0.0f }) - 1.0e-5) > 1.0e-9) {
		std::puts("CONTROL FAILED: the test's own angles");
		return kBroken;
	}
	std::puts("CONTROL ok");
	int failures = 0;
	uint32_t done = 0;
	for (; done < count && failures < kMaxFailures; ++done) {
		std::string text;
		const std::string error = property->run(firstSeed + done, text);
		if (error.empty()) continue;
		++failures;
		std::printf("BUG pclod_%s: expected %s [seed %llu; %s]\n", property->name, error.c_str(), static_cast<unsigned long long>(firstSeed + done), text.c_str());
	}
	std::printf("%s: %u cases, %d failures\n", property->name, done, failures);
	return failures == 0 ? kPass : kBug;
}
