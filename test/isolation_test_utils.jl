expected_graph_isolation() = Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")

expected_worker_isolation() =
    Sys.ARCH in (:x86_64, :aarch64) && (Sys.isapple() || (Sys.islinux() && endswith(Sys.MACHINE, "-gnu")))

function run_isolation_case(file; timeout = 90)
    project = dirname(Base.active_project())
    script = joinpath(@__DIR__, file)
    julia = `$(Base.julia_cmd()) --project=$project --threads=2 $script`
    if Sys.islinux()
        return success(run(ignorestatus(`sh -c 'ulimit -c 0 && exec "$@"' _ timeout --verbose --signal=KILL $(timeout)s $julia`)))
    end
    cmd = ignorestatus(`sh -c 'ulimit -c 0 && exec "$@"' _ $julia`)
    process = run(pipeline(cmd; stdout, stderr); wait = false)
    try
        timedwait(() -> process_exited(process), timeout) == :ok || error("isolation test $file timed out")
        return success(process)
    finally
        process_exited(process) || kill(process, Base.SIGKILL)
        wait(process)
    end
end
