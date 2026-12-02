using AudioPlugins, Test

@testset "Offline CLAP isolation" begin
    if Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        cases = joinpath(@__DIR__, "clap_isolation_cases.jl")
        command = `timeout --verbose --signal=KILL 90s $(Base.julia_cmd()) --project=$project --threads=2 $cases`
        @test success(run(ignorestatus(command)))
    else
        @test_throws ArgumentError clap_scan_isolated("bundle.clap")
        @test_throws ArgumentError IsolatedClapInstance("bundle.clap")
    end
end
