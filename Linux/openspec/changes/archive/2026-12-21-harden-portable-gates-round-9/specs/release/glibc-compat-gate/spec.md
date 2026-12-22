## MODIFIED Requirements

### Requirement: Runtime test is confined to the sysroot
The old-glibc runtime test SHALL verify that every shared object loaded by each started executable and by the layer
comes from the sysroot (the binaries under test and objects inside the build tree under test excepted), and SHALL
fail if any object is resolved from outside it, because the glibc loader falls back to host library directories for
any library the sysroot lacks. This SHALL hold for objects without initializers or constructors as well.

#### Scenario: Library resolved from the host
- **WHEN** an executable or the layer needs a shared library that the sysroot lacks and the host provides
- **THEN** the test fails and names the object and the host path it was loaded from, even if the process itself runs
  successfully

#### Scenario: Everything resolved from the sysroot
- **WHEN** every shared object loaded by the started executables and the layer is a file inside the sysroot
- **THEN** the confinement check passes

#### Scenario: Library without an initializer
- **WHEN** a shared object with no initializer, init array or constructor is loaded with `dlopen` from outside the
  sysroot
- **THEN** it appears in the loader trace the check reads and is reported like any other object
