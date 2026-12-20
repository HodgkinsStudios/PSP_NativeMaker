# Kernel toolchain metadata

The SysMemUserForUser service owns compiled SDK and compiler version metadata for each runtime instance. The original SDK setter (7591C7DB), 3.70 setter (342061E5), and 3.80/3.90 setter (315AD3A0) update the same optional 32-bit value; getter FC114573 returns zero before a value is set. Compiler setter F77D77CB updates a separate optional value. The host partition service exposes both values for inspection. The setters preserve the exact bit patterns, including zero and unrecognized versions, consistent with the reference API model. They do not change the installed firmware version.

Behavioral reference: supplied PPSSPP source, Core/HLE/sceKernelMemory.cpp; implementation is independent and uses NativeMaker's own instance model. Physical PSP validation, additional firmware-specific setters and version-dependent kernel policies remain open. The generic services regression covers persistence, independent values, aliases, zero and runtime isolation.
