-- Checks one part. Given: curve, and results for values the host shows.
-- Returns a Verdict and, for a rejected part, the reason.

-- A global, left behind on purpose: every run starts without it.
runs = (runs or 0) + 1
results.run = runs

-- Windows the curve has to pass: position from/to in mm, force min/max in kN.
local windows = {
    { name = "insertion", from = 5.0,  to = 10.0, min = 0.0, max = 2.0 },
    { name = "end force", from = 19.5, to = 20.0, min = 8.0, max = 12.0 },
}

local _, peakForce = curve:peak()
results.peakForce = peakForce

-- The samples are C++ memory, read in place. kN * mm = J.
local x, f = curve.positions, curve.forces
local work = 0
for i = 2, #f do
    work = work + (x[i] - x[i - 1]) * (f[i] + f[i - 1]) / 2
end
results.work = work

for _, w in ipairs(windows) do
    for i = 1, #f do
        if x[i] >= w.from and x[i] <= w.to and (f[i] < w.min or f[i] > w.max) then
            return Verdict.Rejected, string.format("%s: %.1f kN at %.1f mm", w.name, f[i], x[i])
        end
    end
end
return Verdict.Ok
