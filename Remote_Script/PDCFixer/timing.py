from __future__ import absolute_import, division, unicode_literals

from .constants import MAX_DELAY_SAMPLES


def bar_samples(tempo, sample_rate, sig_num=4, sig_den=4):
    if tempo <= 0.0 or sample_rate <= 0.0:
        return 0
    num = float(sig_num) if sig_num > 0 else 4.0
    den = float(sig_den) if sig_den > 0 else 4.0
    exact = (60.0 / float(tempo)) * (num * (4.0 / den)) * float(sample_rate)
    return int(exact + 0.5) if 1.0 <= exact < 2147483647.0 else 0


def closest_bar_delay(latency, tempo, sample_rate, sig_num=4, sig_den=4, max_delay=MAX_DELAY_SAMPLES):
    """Mirror of computeClosestBarDelay() in pdc_hub.h (must stay bit-identical). 0 when the wrap doesn't fit
    the delay buffer: a partial bar would line up with nothing."""
    bar = bar_samples(tempo, sample_rate, sig_num, sig_den)
    if latency <= 0 or bar <= 0:
        return 0
    rem = int(latency) % bar
    if rem == 0 or bar - rem > max_delay:
        return 0
    return bar - rem
