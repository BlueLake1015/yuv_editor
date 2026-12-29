#!/usr/bin/env python3
"""Writes the Visual Studio projects in vs/ and the two solutions.

Run it after a source file was added or removed. With --check nothing is written, but it is an
error if something would change or if the CMake files list other sources than there are.

Settings for all projects are in vs/XvYuvEditor.props and .targets, which are written by hand.
"""
import pathlib
import re
import sys
import uuid

ROOT = pathlib.Path(__file__).resolve().parent.parent
SPACE = uuid.UUID("6f1c1b0e-6a55-4a0f-9d0c-3d3a2f9f7c11")


def guid(name):
    return "{" + str(uuid.uuid5(SPACE, name)).upper() + "}"


def files(directory, *patterns):
    found = {p for pattern in patterns for p in (ROOT / directory).rglob(pattern)}
    return sorted(str(p.relative_to(ROOT)).replace("/", "\\") for p in found)


LIB, DLL, APP = "StaticLibrary", "DynamicLibrary", "Application"
INCLUDE_VLC = "$(XvVlcDir)sdk\\include"
PROJECTS = {
    "XvYuvEditor": dict(type=APP, sources=["app\\src\\main.cpp"], refs=["XvPixel", "XvMedia", "XvYuvEditorUi"], flags=["XvUseQt", "XvDeployQt"],
                        defines='XV_VERSION="$(XvVersion)"', subsystem="Windows", libs="Qt6EntryPoint$(XvQtDebug).lib",
                        resources=["app\\resources\\xvyuveditor.rc"], other=["app\\resources\\xvyuveditor.manifest"], no_manifest=True),
    "XvYuvEditorUi": dict(type=LIB, sources=[f for f in files("app/src", "*.cpp") if not f.endswith("main.cpp")], headers=files("app/src", "*.h"),
                          refs=[], flags=["XvUseQt"], other=["app\\resources\\app.qrc"]),
    "XvPixel": dict(type=DLL, sources=files("libs/XvPixel", "*.cpp"), headers=files("libs/XvPixel", "*.h"), refs=[], flags=[], defines="XVPIXEL_BUILD"),
    "XvMedia": dict(type=DLL, sources=files("libs/XvMedia", "*.cpp"), headers=files("libs/XvMedia", "*.h"), refs=["XvPixel"],
                    flags=["XvUseFFmpeg", "XvUseVlc"], defines="XVMEDIA_BUILD", includes=INCLUDE_VLC, libdirs="$(XvVlcDir)sdk\\lib", libs="libvlc.lib"),
    "test_pixel": dict(type=APP, sources=["tests\\test_pixel.cpp"], headers=["tests\\check.h"], refs=["XvPixel"], flags=["XvUseFFmpeg"], folder="Tests"),
    "test_media": dict(type=APP, sources=["tests\\test_media.cpp"], headers=["tests\\check.h"], refs=["XvPixel", "XvMedia"], flags=[], folder="Tests"),
    "test_ui": dict(type=APP, sources=["tests\\test_ui.cpp"], refs=["XvPixel", "XvMedia", "XvYuvEditorUi"], flags=["XvUseQt", "XvDeployQt"],
                    libs="Qt6Test$(XvQtDebug).lib", folder="Tests"),
}


def project_xml(name, p):
    out = ['<?xml version="1.0" encoding="utf-8"?>', "<!-- Written by scripts/make_vs_projects.py -->",
           '<Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">', '  <ItemGroup Label="ProjectConfigurations">']
    for c in ("Debug", "Release"):
        out += [f'    <ProjectConfiguration Include="{c}|x64">', f"      <Configuration>{c}</Configuration>", "      <Platform>x64</Platform>",
                "    </ProjectConfiguration>"]
    out += ["  </ItemGroup>", '  <PropertyGroup Label="Globals">', "    <VCProjectVersion>17.0</VCProjectVersion>", "    <Keyword>Win32Proj</Keyword>",
            f"    <ProjectGuid>{guid(name)}</ProjectGuid>", f"    <RootNamespace>{name}</RootNamespace>",
            "    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>"]
    out += [f"    <{flag}>true</{flag}>" for flag in p["flags"]]
    out += ["  </PropertyGroup>", '  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.Default.props" />',
            "  <!-- The toolset of the Visual Studio that opens the project: v143 in 2022, v145 in 2026 -->", '  <PropertyGroup Label="Configuration">',
            f"    <ConfigurationType>{p['type']}</ConfigurationType>", "    <PlatformToolset>$(DefaultPlatformToolset)</PlatformToolset>",
            "    <CharacterSet>Unicode</CharacterSet>",
            "    <UseDebugLibraries Condition=\"'$(Configuration)'=='Debug'\">true</UseDebugLibraries>",
            "    <UseDebugLibraries Condition=\"'$(Configuration)'=='Release'\">false</UseDebugLibraries>", "  </PropertyGroup>",
            '  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.props" />', '  <ImportGroup Label="PropertySheets">',
            '    <Import Project="$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props" Condition="exists(\'$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props\')" Label="LocalAppDataPlatform" />',
            '    <Import Project="XvYuvEditor.props" />', "  </ImportGroup>"]
    if p.get("no_manifest"):
        out += ["  <PropertyGroup>", "    <!-- It comes from the .rc file -->", "    <GenerateManifest>false</GenerateManifest>", "  </PropertyGroup>"]
    out += ["  <ItemDefinitionGroup>"]
    if p.get("includes") or p.get("defines"):
        out += ["    <ClCompile>"]
        if p.get("includes"):
            out += [f"      <AdditionalIncludeDirectories>{p['includes']};%(AdditionalIncludeDirectories)</AdditionalIncludeDirectories>"]
        if p.get("defines"):
            out += [f"      <PreprocessorDefinitions>{p['defines']};%(PreprocessorDefinitions)</PreprocessorDefinitions>"]
        out += ["    </ClCompile>"]
    out += ["    <Link>", f"      <SubSystem>{p.get('subsystem', 'Console' if p['type'] == APP else 'Windows')}</SubSystem>"]
    if p.get("libdirs"):
        out += [f"      <AdditionalLibraryDirectories>{p['libdirs']};%(AdditionalLibraryDirectories)</AdditionalLibraryDirectories>"]
    if p.get("libs"):
        out += [f"      <AdditionalDependencies>{p['libs']};%(AdditionalDependencies)</AdditionalDependencies>"]
    out += ["    </Link>", "  </ItemDefinitionGroup>"]
    for kind, items in item_groups(p):
        out += ["  <ItemGroup>"] + [f'    <{kind} Include="..\\{f}" />' for f in items] + ["  </ItemGroup>"]
    if p["refs"]:
        out += ["  <ItemGroup>"]
        for ref in p["refs"]:
            out += [f'    <ProjectReference Include="{ref}.vcxproj">', f"      <Project>{guid(ref)}</Project>", "    </ProjectReference>"]
        out += ["  </ItemGroup>"]
    return out + ['  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.targets" />', '  <Import Project="XvYuvEditor.targets" />', "</Project>"]


def item_groups(p):
    groups = [("ClInclude", p.get("headers", [])), ("ClCompile", p["sources"]), ("ResourceCompile", p.get("resources", [])), ("None", p.get("other", []))]
    return [(kind, items) for kind, items in groups if items]


def filters_xml(p):
    names = {"ClInclude": "Header files", "ClCompile": "Source files", "ResourceCompile": "Resources", "None": "Resources"}
    groups = item_groups(p)
    out = ['<?xml version="1.0" encoding="utf-8"?>', '<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">', "  <ItemGroup>"]
    for folder in dict.fromkeys(names[kind] for kind, _ in groups):
        out += [f'    <Filter Include="{folder}">', f"      <UniqueIdentifier>{guid('filter ' + folder).lower()}</UniqueIdentifier>", "    </Filter>"]
    out += ["  </ItemGroup>"]
    for kind, items in groups:
        out += ["  <ItemGroup>"]
        for f in items:
            out += [f'    <{kind} Include="..\\{f}">', f"      <Filter>{names[kind]}</Filter>", f"    </{kind}>"]
        out += ["  </ItemGroup>"]
    return out + ["</Project>"]


def solution(year):
    cpp, folder = "{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}", "{2150E333-8FDC-42A3-9474-1A3956D46DE8}"
    major, version = (17, "17.14.36001.1") if year == 2022 else (18, "18.0.11222.15")
    out = ["", "Microsoft Visual Studio Solution File, Format Version 12.00", f"# Visual Studio Version {major}", f"VisualStudioVersion = {version}",
           "MinimumVisualStudioVersion = 17.0.31903.59"]
    for name in PROJECTS:
        out += [f'Project("{cpp}") = "{name}", "vs\\{name}.vcxproj", "{guid(name)}"', "EndProject"]
    out += [f'Project("{folder}") = "Tests", "Tests", "{guid("folder Tests")}"', "EndProject",
            f'Project("{folder}") = "Settings", "Settings", "{guid("folder Settings")}"', "\tProjectSection(SolutionItems) = preProject"]
    out += [f"\t\t{f} = {f}" for f in ("README.md", "vs\\XvYuvEditor.props", "vs\\XvYuvEditor.targets")]
    out += ["\tEndProjectSection", "EndProject", "Global", "\tGlobalSection(SolutionConfigurationPlatforms) = preSolution"]
    out += [f"\t\t{c}|x64 = {c}|x64" for c in ("Debug", "Release")]
    out += ["\tEndGlobalSection", "\tGlobalSection(ProjectConfigurationPlatforms) = postSolution"]
    out += [f"\t\t{guid(n)}.{c}|x64.{what} = {c}|x64" for n in PROJECTS for c in ("Debug", "Release") for what in ("ActiveCfg", "Build.0")]
    out += ["\tEndGlobalSection", "\tGlobalSection(SolutionProperties) = preSolution", "\t\tHideSolutionNode = FALSE", "\tEndGlobalSection",
            "\tGlobalSection(NestedProjects) = preSolution"]
    out += [f"\t\t{guid(n)} = {guid('folder Tests')}" for n, p in PROJECTS.items() if p.get("folder")]
    return out + ["\tEndGlobalSection", "EndGlobal"]


def check_cmake():
    """Every source file has to be in a CMakeLists.txt as well."""
    errors = []
    listed = set()
    for cmake in [ROOT / "app/CMakeLists.txt", ROOT / "tests/CMakeLists.txt", *ROOT.glob("libs/*/CMakeLists.txt")]:
        for name in re.findall(r"[\w/]+\.(?:cpp|h)\b", re.sub(r"#.*", "", cmake.read_text(encoding="utf-8"))):
            listed.add((cmake.parent / name).resolve())
    there = {p.resolve() for d in ("app/src", "libs", "tests") for e in ("*.cpp", "*.h") for p in (ROOT / d).rglob(e)}
    errors += [f"{p.relative_to(ROOT)} is not in CMakeLists.txt" for p in sorted(there - listed)]
    versions = {re.search(pattern, (ROOT / file).read_text(encoding="utf-8-sig"))[1]
                for file, pattern in (("CMakeLists.txt", r"project\(XvYuvEditor VERSION ([\d.]+)"), ("vs/XvYuvEditor.props", r"<XvVersion>([\d.]+)<"),
                                      ("app/resources/xvyuveditor.rc", r'"ProductVersion", "([\d.]+)"'))}
    if len(versions) != 1:
        errors.append(f"different versions: {sorted(versions)}")
    return errors


def main():
    check = "--check" in sys.argv
    results = {}
    for name, p in PROJECTS.items():
        results[f"vs/{name}.vcxproj"] = project_xml(name, p)
        results[f"vs/{name}.vcxproj.filters"] = filters_xml(p)
    for year in (2022, 2026):
        results[f"XvYuvEditor_vs{year}.sln"] = solution(year)
    errors = check_cmake() if check else []
    for file, lines in results.items():
        data = b"\xef\xbb\xbf" + "".join(line + "\r\n" for line in lines).encode()
        path = ROOT / file
        old = path.read_bytes() if path.exists() else b""
        if old.replace(b"\r\n", b"\n") == data.replace(b"\r\n", b"\n"): # git may change the line ends
            continue
        if check:
            errors.append(f"{file} is out of date: run scripts/make_vs_projects.py")
        else:
            path.write_bytes(data)
            print(file)
    print("\n".join(errors), end="\n" if errors else "")
    return 1 if errors else 0


sys.exit(main())
