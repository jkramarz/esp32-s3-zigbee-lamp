/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* Included in the pinned zsdr driver so CCA shares its RF and PHY locks. */
#define CCA_PAIRS 512U
#define CCA_WORDS (CCA_PAIRS * IEEE154_DSP_DECIM + IEEE154_DSP_NTAPS - IEEE154_DSP_DECIM)
#define CCA_DECIM_FULL_SCALE 8192.0f

static atomic_t s2_cca_threshold = ATOMIC_INIT(-40);
static atomic_t s2_cca_last;

void s2_cca_threshold_dbfs(int dbfs)
{
    atomic_set(&s2_cca_threshold, dbfs);
}

int s2_cca_get_threshold_dbfs(void)
{
    return atomic_get(&s2_cca_threshold);
}

int s2_cca_last_dbfs(void)
{
    return (int)atomic_get(&s2_cca_last);
}

static int sdr154_cca(const struct device *dev)
{
    struct sdr154_data *radio = dev->data;
    struct zsdr_rx_burst burst;
    int ret;
    uint64_t energy = 0;
    int dbfs;

    if (!radio_try_take(radio, 25U)) {
        return -ETIMEDOUT;
    }
    if (!radio->sdr_up || !atomic_get(&radio->running)) {
        radio_give(radio);
        return -ENETDOWN;
    }
    if (k_mutex_lock(&phy_lock, K_MSEC(25)) != 0) {
        radio_give(radio);
        return -ETIMEDOUT;
    }
    ret = zsdr_rx_capture(RX_RATE, CCA_WORDS, &burst);
    if (!ret) {
        /* Mix the selected channel to DC and reject energy outside it.
         * The opposite LO sign multiplies alternate premixed samples by -1. */
        size_t count = ieee154_dsp_mix_decimate_side(burst.words, CCA_WORDS,
                                                      high->rx_iq, 1, lo_above);
        for (size_t i = 0; i < count; ++i) {
            int32_t re = high->rx_iq[2U * i];
            int32_t im = high->rx_iq[2U * i + 1U];
            energy += (uint64_t)(re * re + im * im);
        }
        dbfs = energy ? (int)lrintf(10.0f * log10f((float)energy /
                  ((float)count * CCA_DECIM_FULL_SCALE * CCA_DECIM_FULL_SCALE))) : -200;
        atomic_set(&s2_cca_last, dbfs);
        sring_new_gen();
        ret = dbfs >= atomic_get(&s2_cca_threshold) ? -EBUSY : 0;
    }
    k_mutex_unlock(&phy_lock);
    radio_give(radio);
    return ret;
}
