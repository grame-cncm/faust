#
# Acceptance policy : every program of refused/ must be refused, and every program of
# accepted/ accepted, under each option set. `make check` prints one line per program
# and option set, a count, and fails when there is at least one mismatch, or no verdict.
# A refusal counts only when the certification refuses (verdict.sh) : a syntax error, an
# unknown symbol or a crash of the compiler is a mismatch, never an expected refusal.
#

FAUST ?= ../../build/bin/faust

OPTION_SETS := "-lang cpp" "-lang ocpp" "-lang c" "-lang cpp -double" \
               "-lang cpp -mcd 2000" "-lang cpp -dlt 0" "-lang rust -dlt 0" "-lang ocpp -ls" \
               "-lang c -ftz 1"

.PHONY: check check-nocert check-mcs
check:
	@$(FAUST) --version | sed -n 2p
	@bad=0; n=0; \
	for set in $(OPTION_SETS); do \
	  for f in refused/*.dsp accepted/*.dsp; do \
	    n=$$((n+1)); \
	    v=$$(./verdict.sh $(FAUST) $$f $$set); got=$${v%% *}; \
	    want=$${f%%/*}; \
	    if [ "$$got" = "$$want" ]; then echo "ok        $$f [$$set] $$got"; \
	    else echo "MISMATCH  $$f [$$set] $$v, expected $$want"; bad=$$((bad+1)); fi; \
	  done; \
	done; \
	echo "$$n verdicts, $$bad mismatches"; \
	test $$n -gt 0 && test $$bad -eq 0

# -nocert : the programs of nocert/ and the delays whose lower bound only may be negative are
# refused by default and accepted under -nocert ; every other program of refused/ stays refused. The
# programs of accepted/ stay accepted, and those of regions/ are, with and without -nocert
NOCERT_ACCEPTED := refused/delay-slider-negative.dsp $(wildcard nocert/*.dsp)
REGION_SETS := "-lang cpp" "-lang ocpp" "-lang cpp -nocert" "-lang ocpp -nocert" "-lang wasm -ftz 1 -nocert"

check-nocert:
	@$(FAUST) --version | sed -n 2p
	@bad=0; n=0; \
	for f in refused/*.dsp nocert/*.dsp; do \
	  case " $(NOCERT_ACCEPTED) " in *" $$f "*) want=accepted;; *) want=refused;; esac; \
	  for set in "" "-nocert"; do \
	    n=$$((n+1)); \
	    if [ -z "$$set" ]; then w=refused; else w=$$want; fi; \
	    v=$$(./verdict.sh $(FAUST) $$f $$set); got=$${v%% *}; \
	    if [ "$$got" = "$$w" ]; then echo "ok        $$f [$$set] $$got"; \
	    else echo "MISMATCH  $$f [$$set] $$v, expected $$w"; bad=$$((bad+1)); fi; \
	  done; \
	done; \
	for f in accepted/*.dsp; do \
	  n=$$((n+1)); v=$$(./verdict.sh $(FAUST) $$f -nocert); \
	  if [ "$$v" = accepted ]; then echo "ok        $$f [-nocert] $$v"; \
	  else echo "MISMATCH  $$f [-nocert] $$v, expected accepted"; bad=$$((bad+1)); fi; \
	done; \
	for f in regions/*.dsp; do for set in $(REGION_SETS); do \
	  n=$$((n+1)); v=$$(./verdict.sh $(FAUST) $$f $$set); \
	  if [ "$$v" = accepted ]; then echo "ok        $$f [$$set] $$v"; \
	  else echo "MISMATCH  $$f [$$set] $$v, expected accepted"; bad=$$((bad+1)); fi; \
	done; done; \
	echo "$$n verdicts, $$bad mismatches"; \
	test $$n -gt 0 && test $$bad -eq 0

# -mcs : the programs of mcs/ are certified for a duration between 10 and 60 seconds at
# 48000 Hz : accepted by default (-mcs 10), refused under -mcs 60, accepted again under
# -mcs 60 -nocert. Accepted, they print their certified duration, under -lang cpp and under
# -lang ocpp, which writes its code without a factory
check-mcs:
	@$(FAUST) --version | sed -n 2p
	@bad=0; n=0; \
	for f in mcs/*.dsp; do \
	  for set in "" "-mcs 60" "-mcs 60 -nocert"; do \
	    n=$$((n+1)); \
	    if [ "$$set" = "-mcs 60" ]; then w=refused; else w=accepted; fi; \
	    v=$$(./verdict.sh $(FAUST) $$f $$set); got=$${v%% *}; \
	    if [ "$$got" = "$$w" ]; then echo "ok        $$f [$$set] $$got"; \
	    else echo "MISMATCH  $$f [$$set] $$v, expected $$w"; bad=$$((bad+1)); fi; \
	  done; \
	  for lang in cpp ocpp; do \
	    n=$$((n+1)); \
	    if $(FAUST) -lang $$lang $$f -o /dev/null 2>&1 | grep -q "WARNING : this program is certified for"; then \
	      echo "ok        $$f [-lang $$lang] duration printed"; \
	    else echo "MISMATCH  $$f [-lang $$lang] no duration printed"; bad=$$((bad+1)); fi; \
	  done; \
	done; \
	echo "$$n verdicts, $$bad mismatches"; \
	test $$n -gt 0 && test $$bad -eq 0
