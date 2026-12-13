// SPDX-License-Identifier: GPL-2.0
/* ALIENTEK ALPHA V2.4: SAI2 + I2C1 WM8960, Linux 7.2 ASoC. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include "wm8960.h"

#define ALPHA_MCLK 12288000
#define ALPHA_WM8960_HPSEL_MASK GENMASK(3, 2)
#define ALPHA_WM8960_HPSEL_JD3 GENMASK(3, 2)
#define ALPHA_WM8960_HPSWEN BIT(6)
#define ALPHA_WM8960_HPSWPOL BIT(5)
#define ALPHA_WM8960_TOEN BIT(0)

struct alpha_audio {
	struct snd_soc_card card;
	struct snd_soc_dai_link link;
	struct snd_soc_dai_link_component cpu, codec, platform;
	struct snd_soc_component *wm8960;
};

static int alpha_startup(struct snd_pcm_substream *s)
{
	int ret;

	ret = snd_pcm_hw_constraint_single(s->runtime,
					  SNDRV_PCM_HW_PARAM_RATE, 48000);
	if (ret)
		return ret;
	ret = snd_pcm_hw_constraint_single(s->runtime,
					  SNDRV_PCM_HW_PARAM_CHANNELS, 2);
	if (ret)
		return ret;
	return snd_pcm_hw_constraint_mask64(s->runtime,
		SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FMTBIT_S16_LE);
}

static int alpha_link_init(struct snd_soc_pcm_runtime *rtd)
{
	struct alpha_audio *a = snd_soc_card_get_drvdata(rtd->card);
	struct snd_soc_dai *codec_dai = snd_soc_rtd_to_codec(rtd, 0);
	int ret;

	/* SAI supplies MCLK1; WM8960 supplies BCLK and the shared TX LRCLK. */
	ret = snd_soc_dai_set_sysclk(snd_soc_rtd_to_cpu(rtd, 0), 1,
				     ALPHA_MCLK, SND_SOC_CLOCK_OUT);
	if (ret)
		return ret;
	a->wm8960 = codec_dai->component;
	return snd_soc_dai_set_sysclk(codec_dai, WM8960_SYSCLK_MCLK,
				      ALPHA_MCLK, SND_SOC_CLOCK_IN);
}

static int alpha_jack_get(struct snd_kcontrol *ctl,
			  struct snd_ctl_elem_value *value)
{
	struct alpha_audio *a = snd_soc_card_get_drvdata(snd_kcontrol_chip(ctl));
	unsigned int reg = snd_soc_component_read(a->wm8960, WM8960_ADDCTL2);

	value->value.integer.value[0] = !!(reg & ALPHA_WM8960_HPSWEN);
	return 0;
}

static int alpha_jack_put(struct snd_kcontrol *ctl,
			  struct snd_ctl_elem_value *value)
{
	struct alpha_audio *a = snd_soc_card_get_drvdata(snd_kcontrol_chip(ctl));
	bool enable = value->value.integer.value[0];
	int ret;

	if (enable) {
		/* PHONE insertion opens the contact, letting HP_JD pull high. */
		ret = snd_soc_component_update_bits(a->wm8960, WM8960_ADDCTL4,
			ALPHA_WM8960_HPSEL_MASK, ALPHA_WM8960_HPSEL_JD3);
		if (ret < 0)
			return ret;
		ret = snd_soc_component_update_bits(a->wm8960, WM8960_ADDCTL1,
			ALPHA_WM8960_TOEN, ALPHA_WM8960_TOEN);
		if (ret < 0)
			return ret;
	}
	return snd_soc_component_update_bits(a->wm8960, WM8960_ADDCTL2,
			ALPHA_WM8960_HPSWEN | ALPHA_WM8960_HPSWPOL,
			enable ? ALPHA_WM8960_HPSWEN : 0);
}

static const struct snd_soc_ops alpha_ops = {
	.startup = alpha_startup,
};

static const struct snd_soc_dapm_widget alpha_widgets[] = {
	SND_SOC_DAPM_HP("Headphone", NULL),
	SND_SOC_DAPM_SPK("Speaker", NULL),
	SND_SOC_DAPM_MIC("Onboard Mic", NULL),
	SND_SOC_DAPM_LINE("Line In", NULL),
};

static const struct snd_kcontrol_new alpha_controls[] = {
	SOC_SINGLE_BOOL_EXT("Headphone Auto Switch", 0, alpha_jack_get,
			    alpha_jack_put),
	SOC_DAPM_PIN_SWITCH("Headphone"),
	SOC_DAPM_PIN_SWITCH("Speaker"),
	SOC_DAPM_PIN_SWITCH("Onboard Mic"),
	SOC_DAPM_PIN_SWITCH("Line In"),
};

static void alpha_put_node(void *node)
{
	of_node_put(node);
}

static int alpha_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct alpha_audio *a;
	int ret;

	a = devm_kzalloc(dev, sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;
	a->cpu.of_node = of_parse_phandle(dev->of_node, "audio-cpu", 0);
	if (!a->cpu.of_node)
		return dev_err_probe(dev, -EINVAL, "missing audio-cpu\n");
	ret = devm_add_action_or_reset(dev, alpha_put_node, a->cpu.of_node);
	if (ret)
		return ret;
	a->codec.of_node = of_parse_phandle(dev->of_node, "audio-codec", 0);
	if (!a->codec.of_node)
		return dev_err_probe(dev, -EINVAL, "missing audio-codec\n");
	ret = devm_add_action_or_reset(dev, alpha_put_node, a->codec.of_node);
	if (ret)
		return ret;
	a->codec.dai_name = "wm8960-hifi";
	a->platform.of_node = a->cpu.of_node;
	a->link.name = "WM8960";
	a->link.stream_name = "WM8960 PCM";
	a->link.cpus = &a->cpu;
	a->link.num_cpus = 1;
	a->link.codecs = &a->codec;
	a->link.num_codecs = 1;
	a->link.platforms = &a->platform;
	a->link.num_platforms = 1;
	a->link.dai_fmt = SND_SOC_DAIFMT_I2S | SND_SOC_DAIFMT_NB_NF |
			  SND_SOC_DAIFMT_CBP_CFP;
	a->link.init = alpha_link_init;
	a->link.ops = &alpha_ops;
	a->link.symmetric_rate = 1;
	a->link.symmetric_channels = 1;
	a->link.symmetric_sample_bits = 1;
	a->card.dev = dev;
	a->card.owner = THIS_MODULE;
	a->card.dai_link = &a->link;
	a->card.num_links = 1;
	a->card.dapm_widgets = alpha_widgets;
	a->card.num_dapm_widgets = ARRAY_SIZE(alpha_widgets);
	a->card.controls = alpha_controls;
	a->card.num_controls = ARRAY_SIZE(alpha_controls);
	a->card.fully_routed = true;
	snd_soc_card_set_drvdata(&a->card, a);
	ret = snd_soc_of_parse_card_name(&a->card, "model");
	if (ret)
		return ret;
	ret = snd_soc_of_parse_audio_routing(&a->card, "audio-routing");
	if (ret)
		return ret;
	return devm_snd_soc_register_card(dev, &a->card);
}

static const struct of_device_id alpha_of_match[] = {
	{ .compatible = "alientek,alpha-wm8960" },
	{ }
};
MODULE_DEVICE_TABLE(of, alpha_of_match);

static struct platform_driver alpha_driver = {
	.probe = alpha_probe,
	.driver = {
		.name = "alpha-audio",
		.of_match_table = alpha_of_match,
	},
};
module_platform_driver(alpha_driver);
MODULE_DESCRIPTION("ALIENTEK ALPHA WM8960 ASoC machine driver");
MODULE_AUTHOR("ALPHA driver project");
MODULE_LICENSE("GPL");
