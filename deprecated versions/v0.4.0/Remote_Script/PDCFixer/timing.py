from __future__ import absolute_import, division, unicode_literals

from .constants import MAX_DELAY_SAMPLES


def closest_bar_delay(latency, tempo, sample_rate, sig_num=4, sig_den=4, max_delay=MAX_DELAY_SAMPLES):
    """Mirror of computeClosestBarDelay() in pdc_hub.h (must stay bit-identical)."""
    if latency <= 0 or tempo <= 0.0 or sample_rate <= 0.0:
        return 0
    num = float(sig_num) if sig_num > 0 else 4.0
    den = float(sig_den) if sig_den > 0 else 4.0
    bar = int((60.0 / float(tempo)) * (num * (4.0 / den)) * float(sample_rate) + 0.5)
    if bar <= 0:
        return 0
    rem = int(latency) % bar
    if rem == 0:
        return 0
    return min(bar - rem, max_delay)
