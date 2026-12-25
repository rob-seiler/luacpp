// Evaluating measurements with a script: a force-over-position curve is
// checked by check.lua, once per part. The measurements are made up.
//
// Shows large buffers without copying (ArrayView), runs kept apart
// (IsolatedRun), several return values, results in a table and an
// instruction budget.

#include <luaembed/ArrayView.hpp>
#include <luaembed/Bind.hpp>
#include <luaembed/File.hpp>
#include <luaembed/IsolatedRun.hpp>
#include <luaembed/Metatable.hpp>
#include <luaembed/State.hpp>

#include <cmath>
#include <cstddef>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

enum class Verdict { Ok, Rejected };

// One recorded curve. Scripts see the buffers through views, without a copy,
// valid as long as the Curve lives.
class Curve {
public:
	Curve(std::vector<double> positions, std::vector<double> forces)
		: m_positions(std::move(positions)), m_forces(std::move(forces)),
		  m_positionView(m_positions), m_forceView(m_forces) {}
	Curve(const Curve&) = delete;
	Curve& operator=(const Curve&) = delete;

	Lua::ArrayView<const double> positions() const { return m_positionView; }
	Lua::ArrayView<const double> forces() const { return m_forceView; }

	// Heavy work belongs into C++; in Lua a std::pair is two results.
	std::pair<double, double> peak() const {
		std::size_t best = 0;
		for (std::size_t i = 1; i < m_forces.size(); ++i) {
			if (m_forces[i] > m_forces[best]) best = i;
		}
		return {m_positions[best], m_forces[best]};
	}

private:
	std::vector<double> m_positions;
	std::vector<double> m_forces;
	Lua::ArrayView<const double> m_positionView;
	Lua::ArrayView<const double> m_forceView;
};

// 2000 samples over 20 mm: the force rises towards the end position, with a
// bump of @p bump kN around 8 mm.
Curve simulate(double endForce, double bump) {
	std::vector<double> positions;
	std::vector<double> forces;
	for (int i = 1; i <= 2000; ++i) {
		const double x = i * 0.01;
		positions.push_back(x);
		forces.push_back(endForce * std::pow(x / 20.0, 3) + bump * std::exp(-(x - 8.0) * (x - 8.0)));
	}
	return Curve(std::move(positions), std::move(forces));
}

} // namespace

int main(int, char** argv) {
	Lua::State lua(Lua::State::LibBase | Lua::State::LibString);
	Lua::Metatable<Curve>::registerMetatable(lua);
	lua.binding.property<Curve, &Curve::positions>("positions");
	lua.binding.property<Curve, &Curve::forces>("forces");
	lua.binding.method<Curve, &Curve::peak>("peak");
	lua.binding.enumeration<Verdict>("Verdict", {{"Ok", Verdict::Ok}, {"Rejected", Verdict::Rejected}});
	lua.limits.setInstructionBudget(1'000'000); // per run: a script must not stall the line

	// Compiled once, run for every part. The build copies the script next to
	// the executable; errors are logged to std::cerr.
	const std::optional<Lua::LuaRef> check = lua.load(Lua::File(argv[0]).parent_path() / "check.lua");
	if (!check) return 1;

	struct Part {
		const char* name;
		double endForce;
		double bump;
		Verdict expected;
	};
	const Part parts[] = {
		{"good part", 10.0, 0.0, Verdict::Ok},
		{"too loose", 4.0, 0.0, Verdict::Rejected},
		{"jammed at 8 mm", 10.0, 3.0, Verdict::Rejected},
	};

	bool ok = true;
	for (const Part& part : parts) {
		Curve curve = simulate(part.endForce, part.bump);

		// Globals of its own for every run: nothing the script leaves behind
		// reaches the next part.
		Lua::IsolatedRun run(lua);
		const Lua::LuaRef results = lua.newTable();
		run.environment().setField("curve", std::ref(curve));
		run.environment().setField("results", results);

		using Outcome = std::tuple<Verdict, std::optional<std::string>>;
		const std::optional<Outcome> outcome = run.executeReturning<Outcome>(*check);
		if (!outcome) return 1; // the script failed or returned something else

		const auto& [verdict, reason] = *outcome;
		std::cout << part.name << ": " << (verdict == Verdict::Ok ? "OK" : "rejected");
		if (reason) std::cout << " (" << *reason << ')';
		std::cout << "\n  peak force " << results["peakForce"].get<double>() << " kN, work "
		          << results["work"].get<double>() << " J, run number " << results["run"].get<int>() << '\n';
		ok = ok && verdict == part.expected && results["run"].get<int>() == 1;
	}
	return ok ? 0 : 1;
}
