const GAIN = "urn:audioplugins:test:gain"
const INPUT = [0.5, -0.25, 1.0, -0.5]

function build_fault_bundle(dir)
    source = joinpath(@__DIR__, "plugins")
    bundle = mkpath(joinpath(dir, "fault.lv2"))
    name = Sys.isapple() ? "fault.dylib" : "fault.so"
    binary = joinpath(bundle, name)
    run(`$(AudioPlugins._c_compiler()) -std=gnu11 -O2 -fPIC -shared -DAP_TEST_LV2_ISOLATION -o $binary $(joinpath(source, "ap_test_lv2.c"))`)
    cp(joinpath(source, "ap_test_lv2.ttl"), joinpath(bundle, "fault.ttl"))
    write(
        joinpath(bundle, "manifest.ttl"), """
        @prefix lv2: <http://lv2plug.in/ns/lv2core#> .
        @prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .
        <$GAIN> a lv2:Plugin ; lv2:binary <$name> ; rdfs:seeAlso <fault.ttl> .
        """
    )
    return lv2_default_path(dir)
end

function test_standalone_lv2_graph(directory, library, worker; loader_path = nothing, shadow = nothing)
    cc = AudioPlugins._c_compiler()
    probe = joinpath(directory, "graph")
    probe_source = joinpath(@__DIR__, "probe_lv2_graph_isolation.c")
    fault_path = build_fault_bundle(directory)
    path = lv2_default_path(lv2_test_bundle())
    midi_path = lv2_default_path(lv2_midi_test_bundle(; force = true))
    teardown = joinpath(directory, "atom-teardown")
    link = `$cc -std=gnu11 -O2 -Wall -Wextra -Werror -o $probe $probe_source $library -lm`
    run(addenv(link, "LD_LIBRARY_PATH" => loader_path))
    if shadow !== nothing
        rm(shadow)
    end
    command = addenv(`$probe $worker $path $fault_path $midi_path $teardown`, "LD_LIBRARY_PATH" => loader_path)
    return @test success(run(ignorestatus(command)))
end
