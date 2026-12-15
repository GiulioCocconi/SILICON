import { createFileRoute } from "@tanstack/react-router";
import { SiteHeader } from "@/components/SiteHeader";
import { SiteFooter } from "@/components/SiteFooter";
import siliconLogo from "@/assets/silicon-icon.svg";
import demoGif from "@/assets/demo.gif";
import { defaultWasmChannel, useWasmChannels } from "@/wasmChannels";

export const Route = createFileRoute("/")({
  head: () => ({
    meta: [
      { title: "SILICON — Digital Logic Design & Simulation" },
      {
        name: "description",
        content:
          "SILICON is an open-source suite for digital logic design, simulation and computer architecture exploration.",
      },
      { property: "og:title", content: "SILICON — Digital Logic Design & Simulation" },
      {
        property: "og:description",
        content:
          "Design and simulate digital circuits, work with Verilog and explore computer architectures with SILICON.",
      },
      { property: "og:type", content: "website" },
      {
        property: "og:image",
        content:
          "https://raw.githubusercontent.com/GiulioCocconi/SILICON/main/resources/banner.png",
      },
      { name: "twitter:card", content: "summary_large_image" },
      {
        name: "twitter:image",
        content:
          "https://raw.githubusercontent.com/GiulioCocconi/SILICON/main/resources/banner.png",
      },
    ],
  }),
  component: Index,
});

const GH = "https://github.com/GiulioCocconi/SILICON";

const features = [
  {
    color: "var(--silicon-orange)",
    title: "Circuit design",
    desc: "Build digital systems in an interactive schematic editor, from basic gates to reusable hierarchical circuits.",
    items: ["Gates & arithmetic", "Buses & registers", "Reusable subcircuits", "Automatic layout & routing"],
  },
  {
    color: "var(--silicon-blue)",
    title: "Digital simulation",
    desc: "Explore circuit behavior with event-driven simulation, configurable delays and interactive signals.",
    items: ["Clocks & sequential logic", "Waveform viewer", "Editable input stimuli", "Replay & FST export"],
  },
  {
    color: "var(--silicon-green)",
    title: "Verilog & Yosys",
    desc: "Bring supported Verilog designs into editable schematics and export circuits through the Yosys integration.",
    items: ["Verilog import & export", "Hierarchical designs", "Multi-module support", "Source editor"],
  },
  {
    color: "var(--silicon-magenta)",
    title: "Architecture & projects",
    desc: "Explore instruction set architectures and keep circuits, source code and binary data together in a project.",
    items: ["SISL architecture descriptions", "Architecture visualization", "Binary editor & ROMs", ".sil project archives"],
  },
];

const links = [
  {
    href: "#/download",
    label: "Download",
    sub: "Releases & nightlies",
    color: "var(--silicon-orange)",
  },
  {
    href: "#/download",
    label: "Run SILICON online",
    sub: "SILICON in the browser",
    color: "var(--silicon-blue)",
  },
  {
    href: "docs/",
    label: "User Docs",
    sub: "Guides & workflows",
    color: "var(--silicon-green)",
  },
  {
    href: GH,
    label: "GitHub",
    sub: "Source code & issues",
    color: "var(--silicon-magenta)",
    external: true,
  },
];

function Index() {
  const channels = useWasmChannels();
  const onlineChannel = channels[defaultWasmChannel]
    ? defaultWasmChannel
    : channels.unstable
      ? "unstable"
      : channels.stable
        ? "stable"
        : null;

  return (
    <div className="min-h-screen overflow-x-hidden">
      <SiteHeader />

      {/* HERO */}
      <section className="page-shell hero-section">
        <div className="grid md:grid-cols-[1fr_auto] gap-10 items-center">
          <div>
            <h1 className="hero-title font-display">
              Simulate the <br className="hidden sm:block" />
              <span
                className="inline-block max-w-full px-3 py-1 rounded-xl"
                style={{ backgroundColor: "var(--silicon-orange)", color: "var(--silicon-on-accent)" }}
              >
                silicon
              </span>{" "}
              behind it all.
            </h1>
            <p className="hero-copy max-w-xl text-muted-foreground">
              <strong className="text-foreground">SILICON</strong> is an open-source suite for digital logic design, simulation and computer architecture exploration. Build circuits, explore their behavior and work with Verilog in one environment.
            </p>
          </div>
          <div className="hidden md:block">
            <div className="silicon-card p-6" style={{ backgroundColor: "var(--silicon-green)", color: "var(--silicon-on-accent)" }}>
              <img src={siliconLogo} alt="" width={240} height={240} className="block" />
            </div>
          </div>
        </div>

        {/* Quick links bar */}
        <div className="mt-12 sm:mt-16 grid grid-cols-1 sm:grid-cols-2 md:grid-cols-4 gap-4">
          {links.map((l) => (
            <a
              key={l.label}
              href={
                l.label === "Run SILICON online"
                  ? onlineChannel
                    ? `wasm/${onlineChannel}/`
                    : "#/download"
                  : l.href
              }
              target={l.external ? "_blank" : undefined}
              rel={l.external ? "noreferrer" : undefined}
              className="silicon-card p-4 block min-w-0"
            >
              <div
                className="w-10 h-10 rounded-lg border-2 border-foreground mb-3"
                style={{ backgroundColor: l.color }}
              />
              <div className="font-display text-lg break-words">{l.label}</div>
              <div className="mono text-xs text-muted-foreground mt-1 break-words">{l.sub}</div>
            </a>
          ))}
        </div>
      </section>

      {/* FEATURES */}
      <section id="features" className="border-t-2 border-foreground bg-card">
        <div className="page-shell content-section">
          <div className="flex items-end justify-between flex-wrap gap-4 mb-12">
            <h2 className="section-title font-display">Features</h2>
            <p className="mono text-sm text-muted-foreground max-w-md">
              {"// "}From elementary gates to hierarchical digital systems.
            </p>
          </div>

          <div className="grid md:grid-cols-2 gap-6">
            {features.map((f) => (
              <article key={f.title} className="silicon-card card-pad">
                <div className="flex items-start gap-4">
                  <div
                    className="w-12 h-12 sm:w-14 sm:h-14 rounded-xl border-2 border-foreground shrink-0"
                    style={{ backgroundColor: f.color }}
                  />
                  <div className="flex-1 min-w-0">
                    <h3 className="card-title font-display mb-2">{f.title}</h3>
                    <p className="text-muted-foreground mb-4">{f.desc}</p>
                    <ul className="grid grid-cols-1 sm:grid-cols-2 gap-x-4 gap-y-1 mono text-sm">
                      {f.items.map((it) => (
                        <li key={it} className="flex items-center gap-2">
                          <span className="text-foreground">▸</span> {it}
                        </li>
                      ))}
                    </ul>
                  </div>
                </div>
              </article>
            ))}
          </div>
        </div>
      </section>

      {/* TRUTH TABLE / TECH */}
      <section className="border-t-2 border-foreground">
        <div className="page-shell content-section grid md:grid-cols-2 gap-10 items-center">
          <div>
            <h2 className="section-title font-display mb-4">Built for hackers.</h2>
            <p className="text-muted-foreground mb-6">
              Built with C++ and Qt, SILICON runs on Linux and Windows and is also available in the browser through WebAssembly. Explore the source, contribute, or build it yourself.
            </p>
            <div className="flex flex-wrap gap-2 mono text-xs">
              {["C++", "Qt6", "CMake", "Nix", "MinGW", "GitHub Actions", "Doxygen"].map((t) => (
                <span
                  key={t}
                  className="px-3 py-1 rounded-md border-2 border-foreground bg-secondary"
                >
                  {t}
                </span>
              ))}
            </div>
          </div>

          <div className="silicon-card p-0 overflow-hidden min-w-0">
            <div
              className="px-4 py-2 mono text-sm border-b-2 border-foreground flex items-center gap-2"
              style={{ backgroundColor: "var(--silicon-orange)", color: "var(--silicon-on-accent)" }}
            >
              <span className="w-3 h-3 rounded-full bg-foreground" />
              <span>latch.sil</span>
            </div>
            <img src={demoGif} alt="SILICON circuit editor showing an SR latch" className="block w-full h-auto" />
          </div>
        </div>
      </section>

      {/* CTA */}
      <section
        className="border-t-2 border-foreground"
        style={{ backgroundColor: "var(--silicon-magenta)" }}
      >
        <div className="page-shell content-section text-center" style={{ color: "var(--silicon-on-violet)" }}>
          <h2 className="font-display text-3xl sm:text-4xl md:text-6xl mb-4">
            Ready to wire things up?
          </h2>
          <p className="mono text-sm mb-8">
            $ git clone https://github.com/GiulioCocconi/SILICON
          </p>
          <div className="flex flex-wrap justify-center gap-3">
            <a
              href="#/download"
              className="silicon-btn"
              style={{ backgroundColor: "var(--silicon-green)", color: "var(--silicon-on-accent)" }}
            >
              Download SILICON
            </a>
            <a href="docs/" className="silicon-btn">
              Read the Docs
            </a>
          </div>
        </div>
      </section>
      <SiteFooter />
    </div>
  );
}
