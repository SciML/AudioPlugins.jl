using AudioPlugins, Libdl, Test, vst3sdk_jll

include("build_offline.jl")
const HOSTS = build_offline(mktempdir())
const SDK = (joinpath(vst3sdk_jll.artifact_dir, "include", "vst3sdk"), joinpath(vst3sdk_jll.artifact_dir, "lib", "vst3sdk"))
const BUNDLES = (lv2_default_path(lv2_test_bundle()), vst3_test_bundle(SDK))

for (fmt, library, path, id) in (
        (:lv2, HOSTS[1], BUNDLES[1], "urn:audioplugins:test:gain"),
        (:vst3, HOSTS[2], BUNDLES[2], AudioPlugins.VST3_TEST_GAIN),
    )
    @testset "$fmt input frame stride" begin
        host = Libdl.dlopen(library)
        sym(name) = Libdl.dlsym(host, Symbol(fmt, "_", name))
        try
            @test ccall(sym("host_open"), Cint, (Cstring, Cstring, Cdouble, Cdouble, Cdouble), path, id, 48000, 4, 1) == 0
            for (input, channels, expected) in (
                    ([1.0, 2.0, 3.0, 4.0], 1, [1.0, 2.0, 3.0, 4.0]),
                    ([1.0, -1.0, 2.0, -2.0, 3.0, -3.0, 4.0, -4.0], 2, [1.0, 2.0, 3.0, 4.0]),
                    ([1.0, -1.0, 10.0, 2.0, -2.0, 20.0, 3.0, -3.0, 30.0, 4.0, -4.0, 40.0], 3, [1.0, 2.0, 3.0, 4.0]),
                )
                token = ccall(sym("in_fill"), Cdouble, (Ptr{Cdouble}, Clong, Clong), input, 4, channels)
                actual = [ccall(sym("in_sample"), Cdouble, (Cdouble, Cdouble, Cdouble), token, i, 0) for i in 0:3]
                @test actual == expected
            end
        finally
            ccall(sym("host_close"), Cvoid, ())
            Libdl.dlclose(host)
        end
    end
end
