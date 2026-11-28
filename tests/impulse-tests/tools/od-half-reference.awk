# The response expected from a program run in a region that ticks one sample out
# of two (Make.od, mode=half), deduced from its reference response.
#
# A reference holds the responses of 'runs' successive runs of the driver, of equal
# lengths. In a region of cadence 1, 0, 1, 0... the program runs at the samples
# 0, 2, 4... and its output is held in between : each run gives the first half of
# its reference, each value twice.
#
#   awk -v runs=4 -f od-half-reference.awk reference/T.ir > T.ref

NR <= 3 {
    if ($1 == "number_of_frames") {
        total = $3
    }
    print
    next
}

NR == 4 {
    len = total / runs
    if (runs < 1 || len != int(len) || len % 2 != 0) {
        print "od-half-reference: " total " frames are not " runs " runs of even length" > "/dev/stderr"
        exit 1
    }
}

{
    n   = NR - 4
    pos = n % len
    if (pos < len / 2) {
        values = $0
        sub(/^ *[0-9]+ :/, "", values)
        first = (n - pos) + 2 * pos
        printf("%6d :%s\n", first, values)
        printf("%6d :%s\n", first + 1, values)
    }
}
