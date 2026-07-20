/*
 *   This file is provided under a GPLv2 license.  When using or
 *   redistributing this file, you may do so under that license.
 *
 *   GPL LICENSE SUMMARY
 *
 *   Copyright (C) 2026 Diodes Inc. All Rights Reserved.
 *
 *   This program is free software; you can redistribute it and/or modify it
 *   under the terms and conditions of the GNU General Public License,
 *   version 2, as published by the Free Software Foundation.
 *
 *   This program is distributed in the hope that it will be useful, but
 *   WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General
 *   Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License along
 *   with this program; if not, one can be found http://www.gnu.org/licenses/.
 *
 *   The full GNU General Public License is included in this distribution in
 *   the file called "COPYING".
 *
 *   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 *   "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 *   LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 *   A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 *   OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 *   SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 *   LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 *   DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 *   THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 *   OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 *   Diodes PCIe-switch NTB Linux driver
 */

#ifndef NTB_HW_DIODES_H
#define NTB_HW_DIODES_H

#include <linux/types.h>
#include <linux/pci.h>
#include <linux/pci_ids.h>
#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/ntb.h>

/* Use Address Loop-Up Translation (ALUT) instead of Direct Address Translation (DAT) */
#define _USE_ALUT_

/*
 * Diodes PCIe-switches device IDs
 */
#define PSCGRANDE_NAME                  "diodes_ntb"
#define DIODES_VENDOR_ID                0x12D8
#define DIODES_DEVICE_ID_C008           0xC008  /* Gen 3 8-lane, 8-port Switch */
#define DIODES_DEVICE_ID_4004           0x4004  /* Gen 4 4-lane, 4-port Switch */
#define DIODES_DEVICE_ID_4106           0x4106  /* Gen 4 16-lane, 6-port Switch */
#define DIODES_DEVICE_ID_4208           0x4208  /* Gen 4 24-lane, 8-port Switch */
#define DIODES_DEVICE_ID_4316           0x4316  /* Gen 4 32-lane, 16-port Switch */
#define DIODES_DEVICE_ID_4424           0x4424  /* Gen 4 48-lane, 24-port Switch */
#define DIODES_DEVICE_ID_4532           0x4532  /* Gen 4 64-lane, 32-port Switch */
#define DIODES_DEVICE_ID_C124           0xC124  /* Gen 3 24-lane, 24-port Switch */
#define DIODES_DEVICE_ID_C016           0xC016  /* Gen 3 16-lane, 16-port Switch */
#define DIODES_DEVICE_ID_C232           0xC232  /* Gen 3 32-lane, 24-port Switch */
#define DIODES_DEVICE_ID_3232           0x3232  /* Gen 3 32-lane, 32-port Switch */

/* Register offsets and PCIe classes */
#define DIODES_GEN3_REG_OFFSET          0x400    /* Config register offset for Gen3 switch */
#define DIODES_CDEP_CLASS_ID            0x068000 /* PCI Class ID for Custom Downstream Egress Port */
#define DIODES_CLASS_MASK               0xFFFFFF
#define GET_DOMAIN_BASE(x,d)            ((ulong)(x->pMemBasedCdep[d])) /* Get Virtual MMIO Base of target domain CDEP */

#define MAX_NUM_OF_CDEP                 12       /* Maximum supported CDEPs (hardware domains) */

#ifdef _USE_ALUT_
#define NUM_OF_BAR_MW                   2        /* In ALUT mode, only BAR 2/3 (64-bit) is used for memory mapping */
#else
#define NUM_OF_BAR_MW                   4        /* In DAT mode, BAR 2/3 and BAR 4/5 are both used */
#endif

#define MAX_NUM_OF_PEER                 4        /* Maximum peer domains supported by the driver */
#define BAR_MW_START                    2        /* Memory Window BARs start at BAR2 */
#define NUM_OF_SCRATCHPAD               8        /* Number of Scratchpad registers */

#define DIODES_GEN3_DBELL_MASK          0x0000FFFF /* Default Doorbell Mask for Gen3 */

#define DIODES_DBELL_MASK_WIDTH         16       /* Doorbell bits allocated per peer port */
#define DIODES_DBELL_MASK               (BIT_ULL(DIODES_DBELL_MASK_WIDTH) - 1) /* Programmatic Doorbell mask depending on width */


/* CDEP Configuration Registers (BAR0 MMIO) */
#define DIODES_CDEP_CONF                0x0604   /* CDEP Port Configuration register */
#define DIODES_CDEP_CONF_READY          BIT(24)  /* CDEP Port Link Ready bit */
#define DIODES_CDEP_CONF_DOM_SHIFT_GEN4 11       /* Domain shift for Gen4 CDEP */
#define DIODES_CDEP_CONF_DOM_SHIFT_GEN3 12       /* Domain shift for Gen3 CDEP */
#define DIODES_CDEP_CONF_DOM_MASK       0xF      /* Hardware Domain ID Mask */
#define DIODES_CDEP_CONF_BUS_MASK       0xFF     /* Captured Bus Number Mask */

#define DIODES_REQ_ID_REG               0x0608   /* Requester ID register */
#define DIODES_CAPTURED_BUS_NUM_REG     0x0594   /* Captured Bus Number register */

/* CDEP Memory Based Offsets in BAR0 for Gen 4 */
#define DIODES_CDEP0_OFFSET             0x60000
#define DIODES_CDEP1_OFFSET             0x70000
#define DIODES_CDEP2_OFFSET             0x78000
#define DIODES_CDEP3_OFFSET             0x61000
#define DIODES_CDEP4_OFFSET             0x71000
#define DIODES_CDEP5_OFFSET             0x79000

/* CDEP Memory Based Offsets in BAR0 for Gen 3 */
#define DIODES_GEN3_CDEP0_OFFSET        0x60000
#define DIODES_GEN3_CDEP1_OFFSET        0x70000
#define DIODES_GEN3_CDEP2_OFFSET        0x61000
#define DIODES_GEN3_CDEP3_OFFSET        0x71000
#define DIODES_GEN3_CDEP4_OFFSET        0x62000
#define DIODES_GEN3_CDEP5_OFFSET        0x72000
#define DIODES_GEN3_CDEP6_OFFSET        0x63000
#define DIODES_GEN3_CDEP7_OFFSET        0x73000
#define DIODES_GEN3_CDEP8_OFFSET        0x64000
#define DIODES_GEN3_CDEP9_OFFSET        0x74000
#define DIODES_GEN3_CDEP10_OFFSET       0x65000
#define DIODES_GEN3_CDEP11_OFFSET       0x75000

#define DIODES_PCI_ID                  0x0      /* PCI Vendor/Device ID offset at CDEP MMIO */

/* Doorbell Registers (CDEP BAR 0 MMIO) */
#define DIODES_DBELL_STS                0x5C4    /* Doorbell Status (Write 1 to set/trigger) */
#define DIODES_DBELL_CLR                0x5C8    /* Doorbell Clear */
#define DIODES_DBELL_MSK_CLR            0x5CC    /* Doorbell Interrupt Mask Clear (Enable) */
#define DIODES_DBELL_MSK                0x5D0    /* Doorbell Interrupt Mask (Disable) */

/* Scratchpad Registers (CDEP BAR 0 MMIO) */
#define DIODES_SPAD_BASE                0x5E4    /* Base address of Scratchpad registers */

/* Register ID (PCI Configuration Space) */
#define DIODES_PCI_REG_ID               0x524    /* Base address of Programmed RID Table whitelist */
#define DIODES_REG_ID_VALID             BIT(31)  /* Whitelist entry is valid */
#define DIODES_REG_ID_RID_MASK          0xFFFF   /* Requester BDF mask */
#define DIODES_REG_ID_RID_SHIFT         0

/* Direct Address Translation (DAT) Control Registers (PCI Configuration Space) */
#define DIODES_PCI_DAT_CTRL0            0xE8
#define DIODES_PCI_DAT_CTRL1            0xEC
#define DIODES_PCI_DAT_CTRL2            0xF0
#define DIODES_PCI_DAT_CTRL3            0xF4

#define DIODES_DAT_CTRL_EN              BIT(4)   /* Enable Address Translation */
#define DIODES_DAT_CTRL_PREFETCH_DIS    BIT(3)   /* Disable prefetch */
#define DIODES_DAT_CTRL_64BIT           (2 << 1) /* 64-bit addressing */
#define DIODES_DAT_CTRL_32BIT           (0 << 1) /* 32-bit addressing */
#define DIODES_DAT_CTRL_SIZE_MASK       (3 << 1)
#define DIODES_DAT_CTRL_ID_SHIFT        5
#define DIODES_DAT_CTRL_ID_MASK         (0xF << 5) /* Target hardware domain ID */
#define DIODES_DAT_CTRL_CONF_MASK       (DIODES_DAT_CTRL_ID_MASK | \
                                         DIODES_DAT_CTRL_SIZE_MASK | \
                                         DIODES_DAT_CTRL_PREFETCH_DIS)

/* Direct Address Translation (DAT) Translation Registers (BAR 0 MMIO) */
#define DIODES_DAT_BTR2                 0x508    /* BAR2 Base Translation Register */
#define DIODES_DAT_BTR3                 0x50C    /* BAR3 Base Translation Register */
#define DIODES_DAT_BTR4                 0x510    /* BAR4 Base Translation Register */
#define DIODES_DAT_BTR5                 0x514    /* BAR5 Base Translation Register */

/* Address Loop-Up Translation (ALUT) Registers (BAR 0 MMIO) */
#define DIODES_ALUT_PAGE_SIZE           8192     /* Page size of each ALUT entry (8KB) */
#define DIODES_ALUT_NUM_OF_ENTRIES      128      /* Maximum supported ALUT entries */
#define DIODES_ALUT_CTRL                0X518    /* ALUT Control Register (Index & Cmd) */
#define DIODES_ALUT_CTRL_INDEX_MASK     0x0000007F /* Index mask for 128 entries */
#define DIODES_ALUT_CTRL_WRITE          BIT(8)   /* Write trigger command */
#define DIODES_ALUT_DATA_0              0X51C    /* ALUT Low Address & Target Register */
#define DIODES_ALUT_DATA_3DW            BIT(0)   /* 3-Double-Word flag */
#define DIODES_ALUT_DATA_DOMAIN_POS     1
#define DIODES_ALUT_DATA_DOMAIN_MASK    0x0000001E /* Target Domain ID mask */
#define DIODES_ALUT_DATA_0_ADDRESS_MASK (~0x00001FFF) /* Translation Base Address Mask */
#define DIODES_ALUT_DATA_1              0X520    /* ALUT High Address (for 64-bit) */

#define NUM_OF_MW                       DIODES_ALUT_NUM_OF_ENTRIES

/* Link Status Registers decoding */
#define NTB_LNK_STA_SPEED_MASK          0x000f
#define NTB_LNK_STA_WIDTH_MASK          0x03f0
#define NTB_LNK_STA_SPEED(x)            ((x >> 16) & NTB_LNK_STA_SPEED_MASK)
#define NTB_LNK_STA_WIDTH(x)            (((x >> 16) & NTB_LNK_STA_WIDTH_MASK) >> 4)
 

/* Doorbell Event message protocol definitions for Gen3 Scratchpad synchronization */
#define EVT_R_SHIFT_POS                 8
#define EVT_SCRATCHPAD                  BIT(31-EVT_R_SHIFT_POS) /* Indicates message is Scratchpad related */
#define EVT_OP_READ                     BIT(30-EVT_R_SHIFT_POS) /* Scratchpad Read Operation */
#define EVT_OP_WRITE                    0                       /* Scratchpad Write Operation */
#define EVT_OP_S1                       0                       /* Step 1: Request */
#define EVT_OP_S2                       BIT(29-EVT_R_SHIFT_POS) /* Step 2: Response/Acknowledge */
#define EVT_DOMAIN_MASK                 (BIT(28-EVT_R_SHIFT_POS) | BIT(27-EVT_R_SHIFT_POS))
#define EVT_DOMAIN_POS                  (27-EVT_R_SHIFT_POS)    /* Requestor Domain ID position */
#define EVT_TARGET_MASK                 (BIT(26-EVT_R_SHIFT_POS) | BIT(25-EVT_R_SHIFT_POS) | BIT(24-EVT_R_SHIFT_POS))
#define EVT_TARGET_POS                  (24-EVT_R_SHIFT_POS)    /* Target scratchpad index position */
#define EVT_MASK                        (0xFF000000 >> EVT_R_SHIFT_POS)

#define OP_MASK                         (EVT_SCRATCHPAD | EVT_OP_READ | EVT_OP_S2)
#define OP_WRITE_S1                     (EVT_SCRATCHPAD | EVT_OP_WRITE | EVT_OP_S1)
#define OP_WRITE_S2                     (EVT_SCRATCHPAD | EVT_OP_WRITE | EVT_OP_S2)
#define OP_READ_S1                      (EVT_SCRATCHPAD | EVT_OP_READ | EVT_OP_S1)
#define OP_READ_S2                      (EVT_SCRATCHPAD | EVT_OP_READ | EVT_OP_S2)

/* Private device context structure for Diodes PCIe NTB driver */
struct diodes_ntb_dev {
	struct ntb_dev ntb;                      /* Standard Linux NTB device structure */

        ulong xBar0PhysicalAddr;                 /* BAR0 Physical Address (Control register space) */
	ulong xBar0VirtualAddr;                  /* BAR0 Virtual Address (Mapped control registers) */
	ulong xBar0Length;                       /* BAR0 size */

	ulong xBarPhysicalAddr[NUM_OF_BAR_MW];   /* Memory Window BARs Physical Address */
	ulong xBarVirtualAddr[NUM_OF_BAR_MW];    /* Memory Window BARs Mapped Virtual Address */
	ulong xBarLength[NUM_OF_BAR_MW];         /* Memory Window BARs Size */
	
	int CountMW;                             /* Real number of Memory Windows */
	int DividorMW;                           /* Divisor (LUT slots per window) */
	u32 reg_offset;                          /* Generation Register Offset (0 for Gen4, 0x400 for Gen3) */
	
	int iDomainNumber;                       /* Domain ID of this NTB port */
	int iBusNumber;                          /* Bus number of this NTB port */
	unsigned int ReqID;                      /* Requester ID of this port */

        ulong pMemBasedCdep[MAX_NUM_OF_CDEP];    /* Virtual MMIO bases for all target domain CDEPs */
        
        int nPortCount;                          /* Number of active remote peer ports */
        int aryPortIndex[MAX_NUM_OF_CDEP];       /* Maps logical peer index to hardware Domain ID */

        unsigned int link_sta;                   /* Current link status value */
        
        spinlock_t db_event_lock;                /* Lock protecting local doorbell event accumulation */
        unsigned int db_event;                   /* Accumulated local doorbell interrupt bits */
        unsigned int dbMask;                     /* Valid doorbell bitmask */
        
	struct dentry *dbgfs_info;               /* DebugFS info entry node */
	
	spinlock_t lockScratchpad;               /* Lock protecting shadow scratchpads (Gen 3) */
	unsigned int nScratchpad[NUM_OF_SCRATCHPAD]; /* Shadow scratchpad array */
	bool fScratchpadReady;                   /* Gen 3 spad sync wait flag */
};

/* Bus number whitelist table populator */
void FillCapturedBusNumberTable(struct diodes_ntb_dev *ndev, int nTargetDomain, int nSourceDomain, int nBusNumber);

#endif /* NTB_HW_DIODES_H */
