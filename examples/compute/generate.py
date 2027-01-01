#!/usr/bin/env python3
"""Build the checked-in PTX and AMDGPU examples with LLVM, without a GPU SDK."""
import argparse
import hashlib
import pathlib
import shutil
import subprocess
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
KERNELS = {
    "pair_add": ("float", "fadd float %x, %y"),
    "pair_mul": ("float", "fmul float %x, %y"),
    "pair_uadd": ("i32", "add i32 %x, %y"),
    "pair_umul": ("i32", "mul i32 %x, %y"),
    "pair_sub": ("i32", "sub i32 %x, %y"),
    "pair_xor": ("i32", "xor i32 %x, %y"),
    "choose": ("i32", "select i1 %even, i32 %x, i32 %y"),
    "saxpy": ("float", "call float @llvm.fma.f32(float %alpha, float %x, float %y)"),
    "dot4": ("float", "fadd float %ab, %cd"),
    "accumulate": ("i32", "add i32 %tmp, %x"),
}


def inputs(name, ty):
    if name == "dot4":
        code = "  %start = shl i64 %ix, 2\n"
        for i in range(4):
            code += f"  %idx{i} = add i64 %start, {i}\n"
            for arg in "ab":
                code += f"  %ptr{arg}{i} = getelementptr float, ptr addrspace(1) %{arg}, i64 %idx{i}\n"
                code += f"  %{arg}{i} = load float, ptr addrspace(1) %ptr{arg}{i}, align 4\n"
            code += f"  %p{i} = fmul float %a{i}, %b{i}\n"
        return code + "  %ab = fadd float %p0, %p1\n  %cd = fadd float %p2, %p3\n"
    return f"""  %pa = getelementptr {ty}, ptr addrspace(1) %a, i64 %ix
  %pb = getelementptr {ty}, ptr addrspace(1) %b, i64 %ix
  %x = load {ty}, ptr addrspace(1) %pa, align 4
  %y = load {ty}, ptr addrspace(1) %pb, align 4
"""


def module(amd):
    if amd:
        block, thread = "amdgcn.workgroup.id.x", "amdgcn.workitem.id.x"
        abi = "amdgpu_kernel"
        attr = '"amdgpu-flat-work-group-size"="64,64" !reqd_work_group_size !0'
    else:
        block, thread = "nvvm.read.ptx.sreg.ctaid.x", "nvvm.read.ptx.sreg.tid.x"
        abi, attr = "ptx_kernel", '"nvvm.reqntid"="64,1,1"'
    text = f"declare i32 @llvm.{block}()\ndeclare i32 @llvm.{thread}()\n"
    text += "declare float @llvm.fma.f32(float, float, float)\n"
    for name, (ty, op) in KERNELS.items():
        alpha = ", float %alpha" if name == "saxpy" else ""
        extra = after = ""
        if name == "accumulate":
            extra = """  %k = and i32 %y, 15
  br label %loop
loop:
  %iter = phi i32 [0, %active], [%next, %loop]
  %sum = phi i32 [0, %active], [%result, %loop]
  %tmp = mul i32 %sum, %y
"""
            after = """  %next = add i32 %iter, 1
  %again = icmp ult i32 %iter, %k
  br i1 %again, label %loop, label %save
save:
"""
        if name == "choose":
            extra = "  %low = and i32 %i, 1\n  %even = icmp eq i32 %low, 0\n"
        text += f"""define {abi} void @{name}(ptr addrspace(1) %a, ptr addrspace(1) %b, ptr addrspace(1) %c, i32 %n{alpha}) {attr} {{
entry:
  %g = call i32 @llvm.{block}()
  %t = call i32 @llvm.{thread}()
  %base = shl i32 %g, 6
  %i = add i32 %base, %t
  %p = icmp ult i32 %i, %n
  br i1 %p, label %active, label %end
active:
  %ix = zext i32 %i to i64
  %pc = getelementptr {ty}, ptr addrspace(1) %c, i64 %ix
{inputs(name, ty)}{extra}  %result = {op}
{after}  store {ty} %result, ptr addrspace(1) %pc, align 4
  br label %end
end:
  ret void
}}

"""
    if amd:
        text += "!0 = !{i32 64, i32 1, i32 1}\n"
    return text


def record(path, compare):
    if path.suffix == ".ptx":
        lines = [line.rstrip() for line in path.read_bytes().splitlines()]
        path.write_bytes(b"\n".join(lines).rstrip() + b"\n")
    data = path.read_bytes()
    print(hashlib.sha256(data).hexdigest(), path.name)
    if compare and data != (HERE / path.name).read_bytes():
        raise SystemExit("fixture differs: " + path.name)


def compile_source(clang, cpu, source, path):
    flags = (["-x", "cuda", "--cuda-device-only", "--cuda-gpu-arch=" + cpu,
              "-nocudainc", "-nocudalib", "-S"] if cpu.startswith("sm_") else
             ["-x", "c++", "--target=amdgcn-amd-amdhsa", "-mcpu=" + cpu, "-nogpulib", "-c"])
    subprocess.run([clang, *flags, "-O2", "-fno-unroll-loops", "-ffreestanding",
                    "-include", "clang_target.h", source, "-o", path], cwd=HERE, check=True)


def generate(llc, clang, out, compare):
    out = out.resolve()
    for tool in (llc, clang):
        print(subprocess.check_output([tool, "--version"], text=True).splitlines()[0])
    for target in ("ptx", "amdgpu"):
        (out / (target + ".ll")).write_bytes(module(target == "amdgpu").encode())
    for cpu in ("sm_80", "gfx900", "gfx1030"):
        ptx = cpu == "sm_80"
        name = "kernels.ptx" if ptx else cpu + ".elf"
        triple = "nvptx64-nvidia-cuda" if ptx else "amdgcn-amd-amdhsa"
        inputs = ["ptx.ll"] if ptx else ["-filetype=obj", "amdgpu.ll"]
        subprocess.run([llc, "-mtriple=" + triple, "-mcpu=" + cpu, "-O2",
                        *inputs, "-o", name], cwd=out, check=True)
        record(out / name, compare)

        # Compile the existing V3D example source unchanged for each new target.
        path = out / ("shared.ptx" if ptx else "shared-" + name)
        compile_source(clang, cpu, "../v3d/kernels.cu", path)
        record(path, compare)
        path = out / ("packed.ptx" if ptx else "packed-" + name)
        compile_source(clang, "sm_87" if ptx else cpu, "packed.cu", path)
        record(path, compare)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--llc", default="llc")
    parser.add_argument("--clang", help="clang++ next to llc by default")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=pathlib.Path, help="new directory for IR and outputs")
    mode.add_argument("--verify", action="store_true", help="check all nine fixtures byte for byte")
    args = parser.parse_args()
    llc = shutil.which(args.llc)
    if not llc:
        parser.error("supply an LLVM llc with the NVPTX and AMDGPU targets")
    llc = str(pathlib.Path(llc).resolve())
    clang = args.clang or str(pathlib.Path(llc).with_name("clang++"))
    if not shutil.which(clang):
        parser.error("supply a matching clang++ with --clang")
    clang = str(pathlib.Path(shutil.which(clang)).absolute())
    if args.verify:
        with tempfile.TemporaryDirectory() as tmp:
            generate(llc, clang, pathlib.Path(tmp), True)
    else:
        args.output.mkdir()
        generate(llc, clang, args.output, False)


if __name__ == "__main__":
    main()
