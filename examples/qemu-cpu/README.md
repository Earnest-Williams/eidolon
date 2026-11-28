# CPU fixture images
These x86-64 EFI images are examples for disposable QEMU/OVMF guests only.
Use `make check-cpu` at the source root to rebuild them and run the
acceptance suite. The normal image (`boot`) inventories CPU features; the
two CPU fixture images differ by whether the kernel is permitted to enable
vector state. Both include the same isolated AVX2 routine. Do not install
these fixture images to a physical machine.
