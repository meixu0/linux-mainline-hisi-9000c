// SPDX-License-Identifier: GPL-2.0-only
/*
 * HiSilicon Kirin 9000C ("charlotte") cpufreq driver.
 *
 * The CPU clusters do not expose a mainline clock provider.  Instead the
 * firmware/hardware uses the "hw_vote" block at 0xff340000: a frequency is
 * requested by writing the target MHz into a per-cluster vote register and
 * the resulting frequency can be read back from a result register.
 */

#define pr_fmt(fmt)	KBUILD_MODNAME ": " fmt

#include <linux/cpu.h>
#include <linux/cpufreq.h>
#include <linux/err.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/pm_opp.h>
#include <linux/slab.h>

#define HV_COMPATIBLE	"freq-hw-vote"
#define HV_UNIT		1000

struct hv_reg_cfg {
	void __iomem *reg;
	u32 rd_mask;
	u32 wr_mask;
};

struct hvdev {
	const char *name;
	u32 ratio;
	struct hv_reg_cfg result;
	struct hv_reg_cfg vote;
	struct device *dev;
	u32 last_set;
};

struct private_data {
	struct device *cpu_dev;
	struct hvdev *cpu_hvdev;
	bool have_static_opps;
};

static struct device_node *hv_root;
static void __iomem *hv_base;

static int hv_reg_write(const struct hv_reg_cfg *cfg, u32 val)
{
	int shift, width;
	u32 mask;

	if (!cfg || !cfg->reg)
		return -EINVAL;

	shift = ffs(cfg->rd_mask);
	if (shift <= 0)
		return -EPERM;
	shift -= 1;

	width = fls(cfg->rd_mask) - shift;
	mask = (1U << width) - 1;
	if (val > mask)
		val = mask;

	writel(cfg->wr_mask | ((val & mask) << shift), cfg->reg);

	return 0;
}

static int hv_reg_read(const struct hv_reg_cfg *cfg, u32 *val)
{
	int shift;

	if (!cfg || !cfg->reg)
		return -EINVAL;

	shift = ffs(cfg->rd_mask);
	if (shift <= 0)
		return -EINVAL;
	shift -= 1;

	*val = (readl(cfg->reg) & cfg->rd_mask) >> shift;

	return 0;
}

static int hv_parse_reg(struct device_node *np, const char *prop,
			struct hv_reg_cfg *cfg)
{
	u32 spec[3];
	int ret;

	ret = of_property_read_u32_array(np, prop, spec, 3);
	if (ret)
		return ret;

	cfg->reg = hv_base + spec[0];
	cfg->rd_mask = spec[1];
	cfg->wr_mask = spec[2];

	return 0;
}

static int hv_init_base(void)
{
	if (hv_base)
		return 0;

	hv_root = of_find_compatible_node(NULL, NULL, HV_COMPATIBLE);
	if (!hv_root)
		return -ENODEV;

	hv_base = of_iomap(hv_root, 0);
	if (!hv_base)
		return -ENOMEM;

	return 0;
}

static int hv_get_result(struct hvdev *hvdev, u32 *freq_khz)
{
	u32 val;
	int ret;

	if (IS_ERR_OR_NULL(hvdev) || !freq_khz)
		return -ENODEV;
	if (!hvdev->ratio)
		return -EINVAL;

	ret = hv_reg_read(&hvdev->result, &val);
	if (ret)
		return ret;

	*freq_khz = val * HV_UNIT * hvdev->ratio;

	return 0;
}

static int hv_set_freq(struct hvdev *hvdev, u32 freq_khz)
{
	if (IS_ERR_OR_NULL(hvdev))
		return -ENODEV;
	if (!hvdev->ratio)
		return -EINVAL;

	return hv_reg_write(&hvdev->vote, freq_khz / HV_UNIT / hvdev->ratio);
}

static struct hvdev *hvdev_register(struct device *dev, const char *ch_name,
				    const char *vsrc)
{
	struct device_node *ch_np, *vs_np;
	struct hvdev *hvdev;
	u32 ratio = 1;
	int ret;

	ret = hv_init_base();
	if (ret) {
		pr_err("hw_vote is not available: %d\n", ret);
		return ERR_PTR(ret);
	}

	ch_np = of_get_child_by_name(hv_root, ch_name);
	if (!ch_np) {
		pr_err("channel %s not found\n", ch_name);
		return ERR_PTR(-ENODEV);
	}

	vs_np = of_get_child_by_name(ch_np, vsrc);
	if (!vs_np) {
		pr_err("vote source %s not found in %s\n", vsrc, ch_name);
		ret = -ENODEV;
		goto put_ch;
	}

	hvdev = kzalloc(sizeof(*hvdev), GFP_KERNEL);
	if (!hvdev) {
		ret = -ENOMEM;
		goto put_vs;
	}

	hvdev->name = vsrc;
	of_property_read_u32(ch_np, "ratio", &ratio);
	hvdev->ratio = ratio ? ratio : 1;

	ret = hv_parse_reg(ch_np, "result_reg", &hvdev->result);
	if (ret) {
		pr_err("failed to parse result_reg of %s: %d\n", ch_name, ret);
		goto free_hvdev;
	}

	ret = hv_parse_reg(vs_np, "vote_reg", &hvdev->vote);
	if (ret) {
		pr_err("failed to parse vote_reg of %s: %d\n", vsrc, ret);
		goto free_hvdev;
	}

	hvdev->dev = dev;
	hv_get_result(hvdev, &hvdev->last_set);

	of_node_put(vs_np);
	of_node_put(ch_np);

	return hvdev;

free_hvdev:
	kfree(hvdev);
put_vs:
	of_node_put(vs_np);
put_ch:
	of_node_put(ch_np);

	return ERR_PTR(ret);
}

static void hvdev_remove(struct hvdev *hvdev)
{
	if (!IS_ERR_OR_NULL(hvdev))
		kfree(hvdev);
}

static struct hvdev *charlotte_cpu_hvdev_init(struct device *cpu_dev)
{
	struct device_node *np = cpu_dev->of_node;
	const char *ch_name, *vsrc;
	int ret;

	if (!np)
		return ERR_PTR(-ENODEV);

	ret = of_property_read_string_index(np, "freq-vote-channel", 0,
					    &ch_name);
	if (ret) {
		dev_err(cpu_dev, "failed to parse freq-vote-channel\n");
		return ERR_PTR(ret);
	}

	ret = of_property_read_string_index(np, "freq-vote-channel", 1,
					    &vsrc);
	if (ret) {
		dev_err(cpu_dev, "failed to parse vote source\n");
		return ERR_PTR(ret);
	}

	return hvdev_register(cpu_dev, ch_name, vsrc);
}

static int charlotte_set_target(struct cpufreq_policy *policy,
				unsigned int index)
{
	struct private_data *priv = policy->driver_data;
	unsigned long freq = policy->freq_table[index].frequency;

	return hv_set_freq(priv->cpu_hvdev, freq);
}

static unsigned int charlotte_get(unsigned int cpu)
{
	struct cpufreq_policy *policy = cpufreq_cpu_get_raw(cpu);
	struct private_data *priv;
	u32 freq_khz = 0;

	if (!policy)
		return 0;

	priv = policy->driver_data;
	if (!priv || !priv->cpu_hvdev)
		return policy->cur;

	if (hv_get_result(priv->cpu_hvdev, &freq_khz) || !freq_khz)
		return policy->cur;

	return freq_khz;
}

static int charlotte_cpufreq_init(struct cpufreq_policy *policy)
{
	struct cpufreq_frequency_table *freq_table;
	struct private_data *priv;
	struct device *cpu_dev;
	unsigned int transition_latency;
	u32 cur_freq = 0;
	int ret;

	cpu_dev = get_cpu_device(policy->cpu);
	if (!cpu_dev)
		return -ENODEV;

	ret = dev_pm_opp_of_get_sharing_cpus(cpu_dev, policy->cpus);
	if (ret) {
		dev_err(cpu_dev, "failed to get sharing cpus: %d\n", ret);
		return ret;
	}

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	if (!dev_pm_opp_of_cpumask_add_table(policy->cpus))
		priv->have_static_opps = true;

	ret = dev_pm_opp_get_opp_count(cpu_dev);
	if (ret <= 0) {
		dev_dbg(cpu_dev, "OPP table is not ready, deferring probe\n");
		ret = -EPROBE_DEFER;
		goto out_free_opp;
	}

	ret = dev_pm_opp_init_cpufreq_table(cpu_dev, &freq_table);
	if (ret) {
		dev_err(cpu_dev, "failed to init cpufreq table: %d\n", ret);
		goto out_free_opp;
	}

	priv->cpu_dev = cpu_dev;
	priv->cpu_hvdev = charlotte_cpu_hvdev_init(cpu_dev);
	if (IS_ERR(priv->cpu_hvdev)) {
		ret = PTR_ERR(priv->cpu_hvdev);
		goto out_free_table;
	}

	policy->driver_data = priv;
	policy->freq_table = freq_table;
	policy->suspend_freq = dev_pm_opp_get_suspend_opp_freq(cpu_dev) / 1000;
	policy->dvfs_possible_from_any_cpu = true;

	transition_latency = dev_pm_opp_get_max_transition_latency(cpu_dev);
	if (!transition_latency)
		transition_latency = CPUFREQ_DEFAULT_TRANSITION_LATENCY_NS;
	policy->cpuinfo.transition_latency = transition_latency;

	if (hv_get_result(priv->cpu_hvdev, &cur_freq) || !cur_freq)
		policy->cur = freq_table[0].frequency;
	else
		policy->cur = cur_freq;

	return 0;

out_free_table:
	dev_pm_opp_free_cpufreq_table(cpu_dev, &freq_table);
out_free_opp:
	if (priv->have_static_opps)
		dev_pm_opp_of_cpumask_remove_table(policy->cpus);
	kfree(priv);

	return ret;
}

static int charlotte_cpufreq_online(struct cpufreq_policy *policy __maybe_unused)
{
	return 0;
}

static int charlotte_cpufreq_offline(struct cpufreq_policy *policy __maybe_unused)
{
	return 0;
}

static void charlotte_cpufreq_exit(struct cpufreq_policy *policy)
{
	struct private_data *priv = policy->driver_data;

	dev_pm_opp_free_cpufreq_table(priv->cpu_dev, &policy->freq_table);
	if (priv->have_static_opps)
		dev_pm_opp_of_cpumask_remove_table(policy->related_cpus);
	hvdev_remove(priv->cpu_hvdev);
	kfree(priv);
}

static struct cpufreq_driver charlotte_cpufreq_driver = {
	.flags = CPUFREQ_NEED_INITIAL_FREQ_CHECK |
		 CPUFREQ_IS_COOLING_DEV |
		 CPUFREQ_HAVE_GOVERNOR_PER_POLICY,
	.verify = cpufreq_generic_frequency_table_verify,
	.target_index = charlotte_set_target,
	.get = charlotte_get,
	.init = charlotte_cpufreq_init,
	.exit = charlotte_cpufreq_exit,
	.online = charlotte_cpufreq_online,
	.offline = charlotte_cpufreq_offline,
	.name = "charlotte-hv",
	.suspend = cpufreq_generic_suspend,
};

static int __init charlotte_cpufreq_driver_init(void)
{
	struct device_node *np;
	int ret;

	np = of_find_compatible_node(NULL, NULL, HV_COMPATIBLE);
	if (!np)
		return -ENODEV;
	of_node_put(np);

	ret = cpufreq_register_driver(&charlotte_cpufreq_driver);
	if (ret)
		pr_err("failed to register cpufreq driver: %d\n", ret);

	return ret;
}
device_initcall(charlotte_cpufreq_driver_init);

MODULE_DESCRIPTION("HiSilicon Kirin 9000C (charlotte) cpufreq driver");
MODULE_LICENSE("GPL");
