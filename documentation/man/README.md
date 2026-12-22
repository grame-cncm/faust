% man(1) Version 2.98.2 (22-December-2026) | Faust man page

NAME
====

Faust - DSP to C/C++, CMajor, Codebox, CSharp, DLang, Interpreter, Java, LLVM IR, Julia, JSFX, Rust and WebAssembly (wast/wasm)

SYNOPSIS
========

 **faust** \[options] file1 \[file2 ...]

DESCRIPTION
===========

Faust (Functional Audio Stream) is a functional programming language specifically designed for real-time signal processing and synthesis. Faust targets high-performance signal processing applications and audio plug-ins for a variety of platforms and standards.

OPTIONS
===========

Input options:
---------------------------------------

  **-a** \<file>                               wrapper architecture file.

  **-i**        **--inline-architecture-files**   inline architecture files.

  **-A** \<dir>  **--architecture-dir** \<dir>      add the directory \<dir> to the architecture search path.

  **-I** \<dir>  **--import-dir** \<dir>            add the directory \<dir> to the libraries search path.

  **-L** \<file> **--library** \<file>              link with the LLVM module \<file>.


Output options:
---------------------------------------

  **-o** \<file>                               the output file.

  **-e**        **--export-dsp**                  export expanded DSP (with all included libraries).

  **-uim**      **--user-interface-macros**       add user interface macro definitions to the output code.

  **-xml**                                    generate an XML description file.

  **-json**                                   generate a JSON description file.

  **-O** \<dir>  **--output-dir** \<dir>            specify the relative directory of the generated output code and of additional generated files (SVG, XML...).


Code generation options:
---------------------------------------

  **-lang** \<lang> **--language**                 select output language,
                                          'lang' should be asc, c, cpp (default), cmajor, codebox, csharp, dlang, fir, interp, java, jsfx, julia, linen, llvm, nnx, ocpp, rust, sdf3, vhdl or wast/wasm.

  **-single**     **--single-precision-floats**   use single precision floats for internal computations (default).

  **-double**     **--double-precision-floats**   use double precision floats for internal computations.

  **-quad**       **--quad-precision-floats**     use quad precision floats for internal computations.

  **-fx**         **--fixed-point**               use fixed-point for internal computations.

  **-fx**-size    **--fixed-point-size**          fixed-point number total size in bits (-1 is used to generate a unique fixpoint_t type).

  **-es** 1|0     **--enable-semantics** 1|0      use enable semantics when 1 (default), and simple multiplication otherwise.

  **-lcc**        **--local-causality-check**     check causality also at local level.

  **-light**      **--light-mode**                do not generate the entire DSP API.

  **-clang**      **--clang**                     when compiled with clang/clang++, adds specific #pragma for auto-vectorization.

  **-nvi**        **--no-virtual**                when compiled with the C++ backend, does not add the 'virtual' keyword.

  **-fp**         **--full-parentheses**          always add parentheses around binops.

  **-cir**        **--check-integer-range**       kept for compatibility, without effect : a float to integer conversion always saturates.

  **-exp10**      **--generate-exp10**            pow(10,x) replaced by possibly faster exp10(x).

  **-os**         **--one-sample**                generate one sample computation.

  **-ec**         **--external-control**          separated 'control' and 'compute' functions.

  **-it**         **--inline-table**              inline rdtable/rwtable code in the main class.

  **-cm**         **--compute-mix**               mix in outputs buffers.

  **-ct**         **--check-table**               check rtable/rwtable index range and generate safe access code [0/1: 1 by default].

  **-cn** \<name>  **--class-name** \<name>         specify the name of the dsp class to be used instead of mydsp.

  **-scn** \<name> **--super-class-name** \<name>   specify the name of the super class to be used instead of dsp.

  **-pn** \<name>  **--process-name** \<name>       specify the name of the dsp entry-point instead of process.

  **-mcd** \<n>    **--max-copy-delay** \<n>        use a copy delay up to max delay \<n> and a dense delay above (ocpp only) or a ring buffer (defaut 16 samples).

  **-mdd** \<n>    **--max-dense-delay** \<n>       use a dense delay up to max delay \<n> (if enough density) and a ring buffer delay above (ocpp only, default 1024).

  **-mdy** \<n>    **--min-density** \<n>           minimal density (100*number of delays/max delay) to use a dense delays (ocpp only, default 33).

  **-dlt** \<n>    **--delay-line-threshold** \<n>  use a mask-based ring buffer delays up to max delay \<n> and a select based ring buffers above (default INT_MAX samples).

  **-mem**        **--memory-manager**            allocations done using a custom memory manager.

  **-mem**-th \<n> **--memory-manager-threshold** \<n> with -mem, keep the arrays of at most \<n> elements in the DSP object (default 0: every array is allocated by the memory manager).

  **-mem1**       **--memory-manager1**           allocations done using a custom memory manager, using the iControl/fControl and iZone/fZone model.

  **-mem2**       **--memory-manager2**           use iControl/fControl, iZone/fZone model and no explicit memory manager.

  **-mem3**       **--memory-manager3**           use iControl/fControl, iZone/fZone model and no explicit memory manager with access as function parameters.

  **-ls**         **--loop-split**                (ocpp, experimental) emit the materialized DAG as separate loops.

  **-ls**-sched \<s> **--loop-split-scheduling** \<s> intra-loop op order: df (default), bf, model, layers, cs2, cs2b (implies -ls).

  **-ls**-R \<n>   **--loop-split-registers** \<n>  register budget of the model scheduler (default 20, implies -ls).

  **-ls**-U \<n>   **--loop-split-width** \<n>      superscalar width of the model scheduler (default 4, implies -ls).

  **-ls**-fuse    **--loop-split-fuse**           greedy single-consumer fusion of the super-node partition (implies -ls).

  **-ls**-fuse-ops \<n> **--loop-split-fuse-ops** \<n> op-count budget of a fused block (default 1024, compile-time guard; the cost oracle decides, implies -ls-fuse).

  **-mindelay** \<n> **--min-delay** \<n>           (ocpp, experimental) semantic floor for large variable delays: emits max(d, n) when certified dmin \< n and dmax >= 32*n; with n >= vector size, long feedback cycles split legally.

  **-rp**         **--ring-preload**              (ocpp, experimental) ring reads leave as a burst at the head of the loop body, a register move stays at the original slot.

  **-sig**        **--signature**                 (ocpp) print the program's static signature on one line (size, recurrence bound, selects, compute/memory nodes, streams, shapes) before emission -- the material of the option election.

  **-ss** \<n>     **--scheduling-strategy** \<n>   (ocpp, experimental) instruction order of the loop body: 0 depth-first (default), 8 aligned, 9 bank-compositional, 11/12 compositional deep/wide spine.

  **-iirt**       **--iir-transposed**            (ocpp, experimental) transposed emission for the all-pole IIRs of order 2 or more.

  **-lsum**       **--lower-sums**                (ocpp, experimental) recover the polynomial form of large sums before emission.

  **-mxr**        **--matrix-rows**               (ocpp, experimental) group families of parallel rows over a shared vector into matrix-vector emission.

  **-temp** \<n>   **--temp-threshold** \<n>        (ocpp, experimental) materialize single-use expressions of n operations or more as temporaries (1 = SSA form, 0 = off).

  **-stage** \<n>  **--staging-threshold** \<n>     (ocpp, experimental) stage expressions nested deeper than n into named temporaries.

  **-reassoc**    **--reassociate**               (ocpp, experimental) late reassociation of the sums inside single-definition recursive groups (minimal recurrence chain).

  **-lazyselect** **--lazy-select**               (ocpp, experimental) compute the branches of a selection only when selected.

  **-selectn**    **--select-n**                  (ocpp, experimental) rebuild N-way dispatches from their select2 chains (implies -lazyselect).

  **-gatequiv**   **--gate-equivalence**          (ocpp, experimental) one canonical form for the two spellings of a gated signal, so guards reach further.

  **-ls**-cl \<n>  **--loop-split-cl** \<n>         oracle: per-loop per-chunk overhead (default 20 cycles, implies -ls-fuse).

  **-ls**-spill \<n> **--loop-split-spill-weight** \<n> oracle: cycles per register-cycle above R (default 4, implies -ls-fuse).

  **-ls**-load \<n> **--loop-split-load-weight** \<n> oracle: issue slots per buffer load (0 = free, default 1, implies -ls-fuse).

  **-ftz** \<n>    **--flush-to-zero** \<n>         code added to recursive signals [0:no (default), 1:fabs based, 2:mask based (fastest)].

  **-hlf** \<n>    **--hash-load-factor** \<n>      load factor that triggers tlib hash table growth (0.7 by default) ; internal compiler tuning knob, never changes generated code, see TLIB.md.

  **-norui**      **--no-range-ui**               do not constrain the vslider/hslider/nentry values in their [min..max] range, nor read the buttons and checkboxes as 0 or 1 (by default they are : the certification assumes these values).

  **-eta**        **--eta-normalization**         normalization loop with the eta harvest: definitions no longer recursive replace their projections (one pass by default).

  **-etai** \<n>   **--eta-iterations** \<n>        iteration budget of the eta normalization loop (implies -eta; the loop may stop earlier).

  **-fui**        **--freeze-ui**                 whether to freeze vslider/hslider/nentry to a given value (init value by default).

  **-inj** \<f>    **--inject** \<f>                inject source file \<f> into architecture file instead of compiling a dsp file.

  **-scal**       **--scalar**                    generate non-vectorized code (default).

  **-inpl**       **--in-place**                  generates code working when input and output buffers are the same (scalar mode only).

  **-vec**        **--vectorize**                 generate easier to vectorize code.

  **-vs** \<n>     **--vec-size** \<n>              size of the vector (default 32 samples).

  **-lv** \<n>     **--loop-variant** \<n>          [0:fastest, fixed vector size and a remaining loop (default), 1:simple, variable vector size, 2:fixed, fixed vector size].

  **-omp**        **--openmp**                    generate OpenMP pragmas, activates --vectorize option.

  **-pl**         **--par-loop**                  generate parallel loops in --openmp mode.

  **-sch**        **--scheduler**                 generate tasks and use a Work Stealing scheduler, activates --vectorize option.

  **-ocl**        **--opencl**                    generate tasks with OpenCL (experimental).

  **-cuda**       **--cuda**                      generate tasks with CUDA (experimental).

  **-dfs**        **--deep-first-scheduling**     schedule vector loops in deep first order.

  **-g**          **--group-tasks**               group single-threaded sequential tasks together when -omp or -sch is used.

  **-fun**        **--fun-tasks**                 separate tasks code as separated functions (in -vec, -sch, or -omp mode).

  **-fm** \<file>  **--fast-math** \<file>          use optimized versions of mathematical functions implemented in \<file>, use 'faust/dsp/fastmath.cpp' when file is 'def', assume functions are defined in the architecture file when file is 'arch'.

  **-mapp**       **--math-approximation**        simpler/faster versions of 'floor/ceil/fmod/remainder' functions.

  **-noshs**      **--no-share-sums**             keep the dense sums of the normal form (by default they are factored by coefficient and their common sub-sums shared).

  **-noxw**       **--no-exact-weights**          keep the products (1 + w) * y of the normal form (by default, a small w is written w * y + y, read exactly).

  **-nosip**      **--no-scale-in-power**         keep the products 2^(j*k) * pow(t, k) of the normal form (by default, at the sample rate, written pow(2^j * t, k), exactly).

  **-noin**       **--no-integer-narrowing**      keep the conversions to int of the reals computed from integers (by default, int(min(x, float(n))) is written min(int(x), n), exactly).

  **-nomc**       **--no-call-memo**              call a costly function at every sample (by default, in C, C++ and ocpp, a call whose arguments settle, as a smoothed control, is made again only when an argument changed).

  **-noim**       **--no-inline-math**            call the libm for every mathematical function (by default, in C, C++ and ocpp, single precision, sin, cos and tanh are written without a call where the interval of the argument allows ; the sine and the cosine of one argument keep their calls).

  **-nost**       **--no-settled-regime**         compute at every sample what depends only on smoothed controls (by default, in C, C++ and ocpp, it is computed once per block while every smoother has reached its target).

  **-norcp**      **--no-reciprocals**            keep the divisions (by default, outside the cone of the decisions, x / d is written x * (1 / d) when d is slower than the division or divides several signals).

  **-nogt**       **--no-guarded-temps**          compute every temporary at each sample (by default in cpp, c and ocpp, a temporary read only in one branch of a select2 with a slow selector is computed under it).

  **-mcs** \<n>    **--min-certified-seconds** \<n> refuse a program certified for less than n seconds at 48000 Hz (default 10, 0 accepts any duration).

  **-nocert**     **--no-certification**          accept, with a warning, a delay whose lower bound may be negative and a soundfile part beyond its range, held within their range at run time, and a program certified for too short a time.

  **-nosl**       **--no-sum-lanes**              keep the long sums as chains (by default their sample-rate terms are added in 4 interleaved partial sums).

  **-nolt**       **--no-late-taps**              keep the taps of the filters in their order (by default a real FIR adds its tap of delay 0 last, and an IIR its input).

  **-nofam**      **--no-families**               (ocpp) keep the members of a family as scalar code (by default the identical computations on different data read by a sum are computed in one loop over arrays, their sum in lanes).

  **-fam**-split \<n> **--family-split** \<n>       (ocpp) the loop of a family split in two (its terms, then their sum) from n nodes per member (default 24).

  **-noreprc**    **--no-reprc**                  (Rust only) Don't force dsp struct layout to follow C ABI.

  **-ns** \<name>  **--namespace** \<name>          generate C++ or D code in a namespace \<name>.

  **-vhdl**-trace    **--vhdl-trace**             activate trace.

  **-vhdl**-float    **--vhdl-float**             uses IEEE-754 format for samples instead of fixed point.

  **-vhdl**-components \<file> **--vhdl-components** \<file>    path to a file describing custom components for the VHDL backend.

  **-fpga**-mem \<n>     **--fpga-mem** \<n>        FPGA block ram max size, used in -mem1/-mem2 mode.

  **-fpga**-mem-th \<n>  **--fpga-mem-th** \<n>     FPGA array size threshold (in unit of the memory type), used in -mem1/-mem2 mode.

  **-rnt**        **--rust-no-faustdsp-trait**    (Rust only) Don't generate FaustDsp trait implementation.

  **-rnlm**       **--rust-no-libm**              (Rust only) Don't generate FFI calls to libm.


Block diagram options:
---------------------------------------

  **-ps**        **--postscript**                 print block-diagram to a postscript file.

  **-svg**       **--svg**                        print block-diagram to a svg file.

                                          the files go into the \<name>**-svg**/ directory beside the .dsp source (or in the -O directory).

  **-sd**        **--simplify-diagrams**          try to further simplify diagrams before drawing.

  **-drf**       **--draw-route-frame**           draw route frames instead of simple cables.

  **-f** \<n>     **--fold** \<n>                   threshold to activate folding mode during block-diagram generation (default 25 elements).

  **-fc** \<n>    **--fold-complexity** \<n>        complexity threshold to fold an expression in folding mode (default 2).

  **-mns** \<n>   **--max-name-size** \<n>          threshold during block-diagram generation (default 40 char).

  **-sn**        **--simple-names**               use simple names (without arguments) during block-diagram generation.

  **-blur**      **--shadow-blur**                add a shadow blur to SVG boxes.

  **-sc**        **--scaled-svg**                 automatic scalable SVG.

  **-sst** \<n>   **--svg-step** \<n>               print block-diagram to svg files you can step through, sample by sample, in a web browser: each wire shows its value for samples 0 to n-1, computed at 44100 Hz with the controls at their default values unless -ssc changes them; a folded diagram used at several places holds the values of each use (implies -svg).

  **-ssi** \<expr> **--svg-step-input** \<expr>      Faust expression (0 inputs, 1 or as many outputs as process has inputs) giving the test signal fed to process with -sst, evaluated with the definitions of the program (default "1-1'", an impulse).

  **-ssc** \<c>   **--svg-step-control** \<c>       with -sst, set a control (button, checkbox, slider, nentry, by its label) to a value from a sample on: \<c> is label=value or label=value@n (default n = 0), repeatable.

  **-sso** \<s>   **--svg-step-offset** \<s>        with -sst, show samples s to s+n-1 instead of 0 to n-1 (default 0); the first s samples are computed too, so a large offset can reach the -t timeout.


Math doc options:
---------------------------------------

  **-mdoc**       **--mathdoc**                   print math documentation of the Faust program in LaTeX format in a -mdoc folder.

  **-mdlang** \<l> **--mathdoc-lang** \<l>          if translation file exists (\<l> = en, fr, ...).

  **-stripmdoc**  **--strip-mdoc-tags**           strip mdoc tags when printing Faust -mdoc listings.


Debug options:
---------------------------------------

  **-d**          **--details**                   print compilation details.

  **-time**       **--compilation-time**          display compilation phases timing information.

  **-flist**      **--file-list**                 print file list (including libraries) used to eval process.

  **-tg**         **--task-graph**                print the internal task graph in dot format.

  **-sg**         **--signal-graph**              print the internal signal graph in dot format.

  **-rg**         **--retiming-graph**            print the internal signal graph after retiming in dot format.

  **-norm**       **--normalized-form**           print signals in normalized form, as equations with their types, and exit.

  **-me**         **--math-exceptions**           check / for 0 as denominator and remainder, fmod, sqrt, log10, log, acos, asin functions domain.

  **-sts**        **--strict-select**             generate strict code for 'selectX' even for stateless branches (both are computed).

  **-wall**       **--warning-all**               print all warnings.

  **-t** \<sec>    **--timeout** \<sec>             abort compilation after \<sec> seconds (default 120).


Information options:
---------------------------------------

  **-h**          **--help**                      print this help message.

  **-v**          **--version**                   print version information and embedded backends list.

  **-libdir**     **--libdir**                    print directory containing the Faust libraries.

  **-includedir** **--includedir**                print directory containing the Faust headers.

  **-archdir**    **--archdir**                   print directory containing the Faust architectures.

  **-dspdir**     **--dspdir**                    print directory containing the Faust dsp libraries.

  **-pathslist**  **--pathslist**                 print the architectures and dsp library paths.


Certification:
---------------------------------------

  A program is accepted only when the interval analysis proves that its delays stay within their lines. Table indices and soundfile parts are held within their range at run time, a conversion to an integer saturates (NaN gives 0), and an integer remainder by 0 gives 0 (-2147483648 % -1 its exact value, 0). A signal without any valid value (always NaN or an undefined operation) is refused, even when the outputs do not depend on it (**-norm** prints the interval of each equation).

  Under **-wall**, a second analysis checks that no signal computes NaN or an infinity when the audio inputs stay within [-1, 1] and the controls within their ranges : it names the sources it finds, the foreign functions, whose domain is unknown, and the recursions it does not prove contracting. It does not change the code.

  The proof assumes IEEE arithmetic rounded to nearest, the operations computed in the order the code is emitted, and the mathematical functions of the C library within 2 ulps. A C compiler may contract a product and a sum into a fused multiply**-add** : the bounds hold the contracted values too.

  It does not cover code compiled under fast**-math** : the LLVM backend (unless FAUST_DEBUG=FAUST_LLVM_NO_FM), a C++ compiler run with -ffast-math (as faustoptflags may do), or the approximations of -fm, which may reassociate or approximate the operations and produce values the analysis does not bound.

  **-mcs** \<n> sets the shortest certified duration accepted ; -nocert accepts, with a warning, what the analysis may only have approximated.


Environment variables:
---------------------------------------

  FAUST_DEBUG      = FAUST_LLVM1          print LLVM IR before optimisation.

  FAUST_DEBUG      = FAUST_LLVM2          print LLVM IR after optimisation.

  FAUST_DEBUG      = FIR_PRINTER          print FIR after generation.

  FAUST_DEBUG      = FAUST_LLVM_NO_FM     deactivate fast**-math** optimisation in LLVM IR.

  FAUST_LLVM_RELOAD = 1                   reload the LLVM module from its bitcode before the JIT.

  FAUST_OPT        = FAUST_SIG_NO_NORM    deactivate signal normalisation.


Example:
---------------------------------------

faust **-a** jack-gtk.cpp -o myfx.cpp myfx.dsp

SEE ALSO
========

Grame Faust site at: **<https://faust.grame.fr>**

BUGS
====

Please report bugs to: **<https://github.com/grame-cncm/faust/issues>**

AUTHOR
======

Copyright (C) 2002-2026, GRAME - Centre National de Creation Musicale.
All rights reserved.

