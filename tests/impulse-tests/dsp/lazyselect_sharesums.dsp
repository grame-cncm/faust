// -lazyselect regression : ba.selectn over nested sums of the same terms, the
// TX81Z algorithm matrix. shareSums makes the sum of one branch a term of the
// sum of the next (o3 + o2 + o1 inside o4 + o3 + o2 + o1) ; the guards of the
// shared sub-sums must hold every branch that reads them, directly or through
// another sub-sum. Before the fix, branches 6 to 8 read sub-sums left stale
// by their guards (the output of branch 8 was o4 alone).
//
// Below the comment, the source expanded by faust -e -double (libraries 1afe09a,
// faust 7bd9b349c): like the rest of the corpus, it needs no library.

/*
import("stdfaust.lib");

matrix(n, x1, x2, x3, x4) = ba.selectn(8, int(hslider("algorithm %n", n, 1, 8, 1)) - 1,
    x1, x1, x1, x1, x3 + x1, x3 + x2 + x1, x3 + x2 + x1, x4 + x3 + x2 + x1);

// four distinct signals per matrix, nothing shared between the two matrices
ramp(k) = k * 0.001 : (+ : ma.frac) ~ _;
osc(k) = sin(2 * ma.PI * ramp(k));

// branch 6 : a sub-sum read through another sub-sum ; branch 8 : the full sum
process = matrix(6, osc(1), osc(2), osc(3), osc(4)), matrix(8, osc(5), osc(6), osc(7), osc(8));
*/

ID_0 = (+ : \(x17).(x17,(x17 : floor) : -));
ID_1 = ID_0 ~ _;
ID_2 = (0.001 : ID_1);
ID_3 = 6.283185307179586, ID_2;
ID_4 = ID_3 : *;
ID_5 = (ID_4 : sin);
ID_6 = (0.003 : ID_1);
ID_7 = 6.283185307179586, ID_6;
ID_8 = ID_7 : *;
ID_9 = (ID_8 : sin);
ID_10 = ID_9, ID_5;
ID_11 = (ID_10 : +);
ID_12 = (0.002 : ID_1);
ID_13 = 6.283185307179586, ID_12;
ID_14 = ID_13 : *;
ID_15 = (ID_14 : sin);
ID_16 = ID_9, ID_15;
ID_17 = (ID_16 : +);
ID_18 = ID_17, ID_5;
ID_19 = (ID_18 : +);
ID_20 = (0.004 : ID_1);
ID_21 = 6.283185307179586, ID_20;
ID_22 = ID_21 : *;
ID_23 = (ID_22 : sin);
ID_24 = ID_23, ID_9;
ID_25 = (ID_24 : +);
ID_26 = ID_25, ID_15;
ID_27 = (ID_26 : +);
ID_28 = ID_27, ID_5;
ID_29 = (ID_28 : +);
ID_30 = ID_19, ID_29;
ID_31 = ID_19, ID_30;
ID_32 = ID_11, ID_31;
ID_33 = ID_5, ID_32;
ID_34 = ID_5, ID_33;
ID_35 = ID_5, ID_34;
ID_36 = ID_5, ID_35;
ID_37 = _, _;
ID_38 = (ID_37 : \(x3).(\(x4).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),1 : >=),x3,x4 : select2)));
ID_39 = (ID_37 : \(x5).(\(x6).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),3 : >=),x5,x6 : select2)));
ID_40 = ID_38, ID_39;
ID_41 = (ID_40 : \(x7).(\(x8).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),2 : >=),x7,x8 : select2)));
ID_42 = (ID_37 : \(x9).(\(x10).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),5 : >=),x9,x10 : select2)));
ID_43 = (ID_37 : \(x11).(\(x12).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),7 : >=),x11,x12 : select2)));
ID_44 = ID_42, ID_43;
ID_45 = (ID_44 : \(x13).(\(x14).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),6 : >=),x13,x14 : select2)));
ID_46 = ID_41, ID_45;
ID_47 = ID_46 : \(x15).(\(x16).((((hslider("algorithm 6", 6.0, 1.0, 8.0, 1.0) : int),1 : -),4 : >=),x15,x16 : select2));
ID_48 = (ID_36 : ID_47);
ID_49 = (0.005 : ID_1);
ID_50 = 6.283185307179586, ID_49;
ID_51 = ID_50 : *;
ID_52 = (ID_51 : sin);
ID_53 = (0.007 : ID_1);
ID_54 = 6.283185307179586, ID_53;
ID_55 = ID_54 : *;
ID_56 = (ID_55 : sin);
ID_57 = ID_56, ID_52;
ID_58 = (ID_57 : +);
ID_59 = (0.006 : ID_1);
ID_60 = 6.283185307179586, ID_59;
ID_61 = ID_60 : *;
ID_62 = (ID_61 : sin);
ID_63 = ID_56, ID_62;
ID_64 = (ID_63 : +);
ID_65 = ID_64, ID_52;
ID_66 = (ID_65 : +);
ID_67 = (0.008 : ID_1);
ID_68 = 6.283185307179586, ID_67;
ID_69 = ID_68 : *;
ID_70 = (ID_69 : sin);
ID_71 = ID_70, ID_56;
ID_72 = (ID_71 : +);
ID_73 = ID_72, ID_62;
ID_74 = (ID_73 : +);
ID_75 = ID_74, ID_52;
ID_76 = (ID_75 : +);
ID_77 = ID_66, ID_76;
ID_78 = ID_66, ID_77;
ID_79 = ID_58, ID_78;
ID_80 = ID_52, ID_79;
ID_81 = ID_52, ID_80;
ID_82 = ID_52, ID_81;
ID_83 = ID_52, ID_82;
ID_84 = (ID_37 : \(x18).(\(x19).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),1 : >=),x18,x19 : select2)));
ID_85 = (ID_37 : \(x20).(\(x21).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),3 : >=),x20,x21 : select2)));
ID_86 = ID_84, ID_85;
ID_87 = (ID_86 : \(x22).(\(x23).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),2 : >=),x22,x23 : select2)));
ID_88 = (ID_37 : \(x24).(\(x25).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),5 : >=),x24,x25 : select2)));
ID_89 = (ID_37 : \(x26).(\(x27).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),7 : >=),x26,x27 : select2)));
ID_90 = ID_88, ID_89;
ID_91 = (ID_90 : \(x28).(\(x29).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),6 : >=),x28,x29 : select2)));
ID_92 = ID_87, ID_91;
ID_93 = ID_92 : \(x30).(\(x31).((((hslider("algorithm 8", 8.0, 1.0, 8.0, 1.0) : int),1 : -),4 : >=),x30,x31 : select2));
ID_94 = (ID_83 : ID_93);
ID_95 = ID_48, ID_94;
process = ID_95;
