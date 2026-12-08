// the gain minus the position of a fixed point of a mass-interaction model
import("stdfaust.lib");
process = _ <: *(0.5), (_ : mi.ground(0.)) : -;
