# Diodes PCIe Switch NTB Driver (`ntb_hw_diodes`)

An out-of-tree Linux kernel hardware driver for **Diodes PCIe Non-Transparent Bridge (NTB)** switches, supporting both Gen 3 and Gen 4 hardware families. It registers itself into the standard Linux NTB subsystem, enabling inter-domain communication, doorbells, and scratchpads across host systems partition domains.

---

## 🚀 Key Features

* **Multi-Port Support**: Implements multi-port NTB APIs supporting point-to-multipoint communication across up to 4 partitions.

---

## 📋 Requirements

* **Minimum Kernel Version**: **Linux 4.14+** (Required due to multi-port NTB subsystem API changes and `pci_alloc_irq_vectors` dependencies).
* **Supported Devices**:
  * **Gen 3 Devices**: `C008`, `C124`, `C016`, `C232`, `3232`
  * **Gen 4 Devices**: `4004`, `4106`, `4208`, `4316`, `4424`, `4532`

---

## 🛠️ Build and Installation

### 1. Compilation
To compile the driver module under your current kernel environment:
```bash
make -C /lib/modules/$(uname -r)/build M=$(pwd) modules
```

### 2. Loading the Module
Load the driver with optional parameters:
```bash
# MW_ORDER controls the number of memory windows (1 << MW_ORDER). Default is 3 (8 windows).
# RID specifies an additional whitelisted Requester ID (e.g. 0x0100 for BDF 01:00.0) (option)
sudo insmod ntb_hw_diodes.ko MW_ORDER=3 RID=0x0100
```

### 3. Unloading the Module
```bash
sudo rmmod ntb_hw_diodes
```

---

## 📄 License
This driver is licensed under the terms of the GNU General Public License (GPL) version 2.
