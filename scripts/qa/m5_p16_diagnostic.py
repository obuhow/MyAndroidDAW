"""Isolated P16 experiments; the normative witness is never run here."""

import os
import pathlib
import signal
import subprocess
import sys
import time


ROOT_PROBE = r"""
void probeCacheRoot(const std::filesystem::path &root) {
    const auto first = root / "first-cache-root";
    const auto second = root / "other-cache-root";
    std::filesystem::create_directories(first);
    std::filesystem::create_directories(second);
    auto memory = std::make_shared<M5MemoryReservation::Ledger>();
    auto disk = std::make_unique<M5DiskReservation::Ledger>(0);
    const M5MetadataAllocator<char> allocator{memory, M5RenderBudget::kAggregate};
    const auto descriptors = [](const std::filesystem::path &path) {
        int count = 0;
        for (const auto &entry : std::filesystem::directory_iterator("/proc/self/fd")) {
            std::error_code error;
            if (std::filesystem::read_symlink(entry.path(), error) == path && !error)
                ++count;
        }
        return count;
    };
    const auto sample = [&](const char *stage) {
        const auto requested = liveSnapshot();
        const auto owned = ownedLiveSnapshot();
        const auto usage = memory->usage();
        const auto generation = categoryIndex(Category::Generation);
        const auto metadata = categoryIndex(Category::Metadata);
        std::printf("P16 root stage=%s generation_requested=%zu generation_owned=%zu "
                    "metadata_requested=%zu metadata_owned=%zu aggregate_reserved=%llu "
                    "metadata_reserved=%llu disk_reserved=%llu first_fds=%d second_fds=%d\n",
                    stage, requested[generation], owned[generation], requested[metadata],
                    owned[metadata], static_cast<unsigned long long>(usage.aggregate),
                    static_cast<unsigned long long>(usage.metadata),
                    static_cast<unsigned long long>(disk ? disk->load() : 0),
                    descriptors(first), descriptors(second));
        std::fflush(stdout);
    };
    const auto reconcile = [&](const std::filesystem::path &path) {
        if constexpr (kProbeHasReconcile) {
            // Same scope and allocator as production admission.
            M5_PREPARATION_MEMORY(Generation);
            const auto admit = [&]<class Ledger>(Ledger &ledger) {
                if constexpr (requires { ledger.reconcile(path, allocator); })
                    return ledger.reconcile(path, allocator);
                return false;
            };
            require(admit(*disk), "cache-root reconciliation failed");
        }
    };
    sample("before");
    reconcile(first);
    sample("first");
    reconcile(first);
    sample("repeat");
    reconcile(second);
    sample("second");
    disk.reset();
    sample("destruction");
}

"""


CONTROL = r"""
        if (argc == 3 && std::string_view(argv[2]) == "--p16-failure-control") {
            const auto free = [](void *p) { ::operator delete(p); };
            std::unique_ptr<void, decltype(free)> mismatch;
            {
                M5_PREPARATION_MEMORY(Generation);
                mismatch.reset(::operator new(257));
            }
            std::puts("P16 START deliberate allocator lifetime failure");
            std::fflush(stdout);
            printProductionLifetime("p16 deliberate lifetime mismatch");
            return 2;
        }
"""


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"overlay anchor count {text.count(old)}: {old!r}")
    return text.replace(old, new, 1)


def add_probes(original, joint):
    snippet = f"constexpr bool kProbeHasReconcile = {str(joint).lower()};\n" + ROOT_PROBE
    result = replace_once(
        original,
        "void verifyProductionOwnership(const std::filesystem::path &root) {",
        snippet + "void verifyProductionOwnership(const std::filesystem::path &root, "
        "bool firstActiveOnly = false) {",
    )
    result = replace_once(
        result,
        '    gate.armed.store(true);\n    require(submit(*engine, cache)',
        '    if (firstActiveOnly) {\n'
        '        std::puts("P16 END first production Active");\n'
        '        std::fflush(stdout);\n'
        '        return;\n'
        '    }\n\n'
        '    gate.armed.store(true);\n    require(submit(*engine, cache)',
    )
    return replace_once(
        result,
        "        verifyContract();\n",
        CONTROL
        + '        if (argc == 3 && std::string_view(argv[2]) == "--p16-cache-root") {\n'
        + "            probeCacheRoot(std::filesystem::canonical(root));\n"
        + "            return 0;\n"
        + "        }\n"
        + '        if (argc == 3 && std::string_view(argv[2]) == "--p16-first-active") {\n'
        + '            std::puts("P16 START first production Active");\n'
        + "            std::fflush(stdout);\n"
        + "            verifyProductionOwnership(root, true);\n"
        + "            return 0;\n"
        + "        }\n"
        + "        verifyContract();\n",
    )


def unlock_before_check(text):
    start = text.index("    const RegistryLock lock;", text.index("void printProductionLifetime"))
    end = text.index('\n    std::printf("production_lifetime', start)
    original = text[start:end]
    snapshot = """    AllocationBytes pcm, timeline, metadata, memory, nonPool, source, generation;
    {
        const RegistryLock lock;
        pcm = gPcmResident.bytes;
        timeline = gTimelineResident.bytes;
        metadata = gAccounts[categoryIndex(Category::Metadata)].bytes;
        memory = gPreparation.bytes;
        nonPool = gNonPool.bytes;
        source = gAccounts[categoryIndex(Category::SourcePcm)].bytes;
        generation = gAccounts[categoryIndex(Category::Generation)].bytes;
    }
    std::printf("P16 lifetime stage=%s requested=%zu owned=%zu aggregate_reserved=%llu "
                "generation_requested=%zu generation_owned=%zu metadata_reserved=%llu\\n",
                stage, memory.requested, memory.owned(),
                static_cast<unsigned long long>(usage.aggregate), generation.requested,
                generation.owned(), static_cast<unsigned long long>(usage.metadata));
    std::fflush(stdout);
"""
    section_end = text.index("\n}", end)
    return (
        text[:start]
        + snapshot
        + original[original.index("    // With no worker") :]
        + text[end:section_end]
        .replace("gNonPool.bytes.requested", "nonPool.requested")
        .replace("gAccounts[categoryIndex(Category::SourcePcm)].bytes.requested", "source.requested")
        + text[section_end:]
    )


def notice(message):
    print("::notice title=M5 P16::" + message.replace("%", "%25").replace("\n", "%0A"))


def run_probe(binary, out, label, mode, seconds):
    path = out / f"{label}.log"
    start = time.monotonic()
    timed_out = False
    with path.open("w") as log:
        command = [binary, out / f"scratch-{label}", mode]
        with subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT,
                              start_new_session=True) as process:
            try:
                result = process.wait(timeout=seconds)
            except subprocess.TimeoutExpired:
                timed_out = True
                try:
                    for task in pathlib.Path(f"/proc/{process.pid}/task").iterdir():
                        stat = (task / "stat").read_text().split(") ", 1)[1].split()
                        wchan = (task / "wchan").read_text().strip()
                        log.write(f"P16 thread tid={task.name} state={stat[0]} "
                                  f"user_ticks={stat[11]} system_ticks={stat[12]} wchan={wchan}\n")
                except OSError as error:
                    log.write(f"P16 thread state unavailable: {error}\n")
                finally:
                    os.killpg(process.pid, signal.SIGKILL)
                result = process.wait(timeout=3)
        log.write(f"P16 result probe={label} timed_out={int(timed_out)} exit={result} "
                  f"elapsed_seconds={time.monotonic() - start:.3f}\n")
    output = path.read_text()
    for line in output.splitlines():
        if line.startswith(("P16 ", "preparation_memory_witness=FAIL:")):
            notice(line)
    return timed_out, result, output


def main():
    source, out = (pathlib.Path(arg).resolve() for arg in sys.argv[1:3])
    expected, profile = sys.argv[3:]
    joint = profile == "joint"
    out.mkdir(parents=True, exist_ok=True)
    sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=source, text=True).strip()
    if sha != expected:
        raise RuntimeError(f"expected {expected}, got {sha}")
    identity = subprocess.check_output(
        ["git", "show", "-s", "--format=%H %T"], cwd=source, text=True
    ).strip()
    overlay = subprocess.check_output(
        ["git", "show", "-s", "--format=%H %T"], cwd=pathlib.Path(__file__).parent, text=True
    ).strip()
    (out / "identity.txt").write_text(f"source: {identity}\noverlay: {overlay}\n")
    notice(f"profile={profile} source={identity} overlay={overlay}")

    file = source / "core-dsp/tests/witnesses/M5PreparationMemoryWitness.cpp"
    probed = add_probes(file.read_text(), joint)
    build = source / "build-p16"
    subprocess.run(
        ["cmake", "-S", source / "core-dsp", "-B", build,
         "-DCMAKE_BUILD_TYPE=Release", "-DCORE_DSP_BUILD_TESTS=ON",
         "-DCMAKE_CXX_FLAGS=-Wall -Wextra -Wpedantic -Werror"],
        check=True, timeout=90,
    )

    def compile_probe(label, code):
        file.write_text(code)
        diff = subprocess.check_output(["git", "diff", "--", file], cwd=source)
        (out / f"{label}.patch").write_bytes(diff)
        with (out / f"{label}-build.log").open("w") as build_log:
            subprocess.run(
                ["cmake", "--build", build, "--target", "m5_preparation_memory_witness",
                 "--parallel", "2"],
                check=True, timeout=420, stdout=build_log, stderr=subprocess.STDOUT,
            )

    binary = build / "m5_preparation_memory_witness"
    explicit_failure = "preparation_memory_witness=FAIL: p16 deliberate lifetime mismatch"
    mode = "--p16-failure-control"
    if joint:
        compile_probe("original", probed)
        timed_out, status, log = run_probe(binary, out, "witness-red", mode, 3)
        if not (timed_out and status == -signal.SIGKILL
                and "P16 START deliberate allocator lifetime failure" in log
                and "P16 lifetime " not in log and explicit_failure not in log):
            raise RuntimeError("P16-B RED did not reproduce")

    compile_probe("snapshot", unlock_before_check(probed))
    if joint:
        timed_out, status, log = run_probe(binary, out, "witness-green", mode, 3)
        if (timed_out or status != 1 or explicit_failure not in log.splitlines()
                or "preparation_memory_witness=PASS" in log):
            raise RuntimeError("P16-B GREEN did not report the expected explicit failure")

    timed_out, status, log = run_probe(binary, out, "cache-root", "--p16-cache-root", 10)
    if timed_out or status != 0:
        raise RuntimeError("cache-root probe did not complete")
    samples = {
        fields["stage"]: {key: int(value) for key, value in fields.items() if key != "stage"}
        for line in log.splitlines()
        if line.startswith("P16 root ")
        for fields in [dict(token.split("=", 1) for token in line.split()[2:])]
    }
    first = samples["first"]
    before = samples["before"]
    second = samples["second"]
    timed_out, status, log = run_probe(binary, out, "first-active", "--p16-first-active", 30)
    if joint:
        root_red = (
            first["first_fds"] == 1 and second["second_fds"] == 1
            and first == samples["repeat"] and before == samples["destruction"]
            and 0 < first["generation_requested"] < second["generation_requested"]
            and first["aggregate_reserved"] == second["aggregate_reserved"]
            == before["aggregate_reserved"]
        )
        active_red = (not timed_out and status == 1
                      and "preparation_memory_witness=FAIL: active" in log.splitlines())
        notice(f"P16-A root_red={int(root_red)} active_red={int(active_red)}")
        if not (root_red and active_red):
            raise RuntimeError("P16-A hypothesis did not reproduce at both seams")
    elif (not all(sample == before for sample in samples.values())
          or timed_out or status != 0 or "P16 END first production Active" not in log):
        raise RuntimeError("historical accounting control did not pass")


if __name__ == "__main__":
    main()
