// a demand that is 0 or 1 as long as the counter does not wrap, which the analysis does not prove : refused,
// and under -nocert accepted, the circuit running once when the demand is not 0
process = (+(1) ~ _ : %(2)), _ : ondemand(+ ~ _);
