import subprocess
import csv
import matplotlib.pyplot as plt

# --- Configuration ---
executable = "./sim"   # compiled simulator
modes = ["udp", "tcp"] # protocols to test
loss_rates = [0.0, 0.02, 0.05, 0.1, 0.2]  # vary packet loss

# --- Run experiments & collect results ---
results = []
for mode in modes:
    for loss in loss_rates:
        cmd = [
            executable,
            "--mode", mode,
            "--packets", "200",
            "--size", "1000",
            "--loss", str(loss),
            "--delay", "30",
            "--jitter", "10",
            "--bw", "5"
        ]
        output = subprocess.check_output(cmd, text=True)

        # Parse printed results
        lines = output.strip().split("\n")

        # ✅ Initialize defaults so keys always exist
        metrics = {
            "mode": mode,
            "loss": loss,
            "throughput": 0.0,
            "latency": 0.0,
            "loss_rate": 0.0
        }

        for line in lines:
            if line.startswith("Throughput:"):
                try:
                    metrics["throughput"] = float(line.split()[1])
                except ValueError:
                    pass
            elif line.startswith("Average latency:"):
                # Safer parsing (skip words until we find a number)
                for token in line.split():
                    try:
                        metrics["latency"] = float(token)
                        break
                    except ValueError:
                        continue
            elif line.startswith("Loss rate:"):
                val = line.split()[2].replace("%", "")  # remove '%'
                try:
                    metrics["loss_rate"] = float(val)
                except ValueError:
                    pass

        results.append(metrics)

# --- Save to CSV ---
with open("results.csv", "w", newline="") as f:
    writer = csv.DictWriter(f, fieldnames=results[0].keys())
    writer.writeheader()
    writer.writerows(results)

# --- Visualization ---
# Throughput vs. Loss Rate
plt.figure(figsize=(8, 5))
for mode in modes:
    xs = [r["loss"] for r in results if r["mode"] == mode]
    ys = [r["throughput"] for r in results if r["mode"] == mode]
    plt.plot(xs, ys, marker="o", label=f"{mode.upper()}")
plt.xlabel("Packet Loss Probability")
plt.ylabel("Throughput (Mb/s)")
plt.title("Throughput vs Packet Loss")
plt.legend()
plt.grid(True)
plt.show()

# Latency vs. Loss Rate
plt.figure(figsize=(8, 5))
for mode in modes:
    xs = [r["loss"] for r in results if r["mode"] == mode]
    ys = [r["latency"] for r in results if r["mode"] == mode]
    plt.plot(xs, ys, marker="o", label=f"{mode.upper()}")
plt.xlabel("Packet Loss Probability")
plt.ylabel("Average Latency (ms)")
plt.title("Latency vs Packet Loss")
plt.legend()
plt.grid(True)
plt.show()

