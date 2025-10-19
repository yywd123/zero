# Zero OS

A simple UEFI-based operating system kernel, suitable for learning the fundamentals of operating system development.

## Project Features

- **UEFI Based**: Developed using the modern firmware interface
- **Modular Design**: Includes independent modules such as interrupt handling, memory management, and task scheduling
- **Supports Multi-core Boot**: Implements basic SMP support
- **Hardware Drivers**: Includes basic drivers for serial ports, HPET, and APIC

## Key Features

- Memory Management: Paging mechanism, physical memory allocation, heap memory management
- Interrupt Handling: IDT initialization and interrupt handling framework
- Multi-core Support: AP startup and IPI communication
- Hardware Drivers: Serial output, HPET timer, APIC control
- Task Scheduling: Basic task creation and scheduling mechanism

## Development Environment

- Programming Languages: C and Assembly
- Build Tools: Supports the xmake build system
- Debugging: Debug information can be output via serial port

## Usage Instructions

1. Install the xmake build tool
2. Set up the OVMF development environment
3. Build using xmake
4. Test using QEMU or physical hardware

## Project Structure

- `include/` - Header files directory
  - `arch/` - Architecture-specific headers
  - `drv/` - Driver-related headers
  - `mm/` - Memory management headers
  - `task/` - Task-related headers
  - `utils/` - Utility headers
- `src/` - Source code directory
  - `arch/` - Architecture-specific implementations
  - `drv/` - Driver implementations
  - `mm/` - Memory management implementations
  - `task/` - Task system implementations
  - `utils/` - Utility implementations
- `tools/` - Development tools
- `doc/` - Documentation directory

## Learning Resources

- Fundamentals of operating system development
- UEFI development documentation
- x86-64 architecture manuals
- Hardware driver development guides

## Contribution Guidelines

Improvements and extensions to the project are welcome. You can contribute in the following ways:
1. Submit issues to report bugs or make suggestions
2. Submit pull requests to fix issues or add new features
3. Improve documentation and learning resources

## License

This project uses the MIT License. For details, please refer to the LICENSE file.