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

#include <linux/stddef.h>
#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/bitops.h>
#include <linux/sizes.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/pci.h>
#include <linux/aer.h>
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/debugfs.h>
#include <linux/hwmon.h>
#include <linux/hwmon-sysfs.h>
#include <linux/wait.h>
#include <linux/ntb.h>

#include "ntb_hw_diodes.h"

#define NTB_NAME	        "ntb_hw_diodes"
#define NTB_DESC	        "Diodes PCI-E Non-Transparent Bridge Driver"
#define NTB_VER		"1.0.0"
#define NTB_IRQNAME	"ntb_irq_diodes"

MODULE_DESCRIPTION(NTB_DESC);
MODULE_VERSION(NTB_VER);
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("simon_cheng@diodes.com");

static struct dentry *dbgfs_topdir;
static DECLARE_WAIT_QUEUE_HEAD(wqScratchpad);


#ifdef _USE_ALUT_
static int MW_ORDER = 3;
module_param(MW_ORDER, int, S_IRUGO | S_IWUSR);
MODULE_PARM_DESC(MW_ORDER, "Exponent n for number of memory windows (CountMW = 2^n)");
#endif

static uint RID = 0;
module_param(RID, hexint, S_IRUGO | S_IWUSR);
MODULE_PARM_DESC(RID, "Specified RID");

static bool DMA_32_ONLY = false;
module_param(DMA_32_ONLY, bool, S_IRUGO | S_IWUSR);
MODULE_PARM_DESC(DMA_32_ONLY, "DMA 32bit addressing only");

///////////////////////////////////////////////////

/*=============================================================================
 *                         1. NTB Port operations
 *=============================================================================
 */

static int diodes_ntb_port_number(struct ntb_dev *ntb)
{
        struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	return ndev->iDomainNumber;
}

static int diodes_ntb_peer_port_count(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	return ndev->nPortCount;	
}


static int diodes_ntb_peer_port_number(struct ntb_dev *ntb, int pidx)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
        int nPort = 0;	
        u32 nValue;
	
	if (pidx < 0 || pidx >= ndev->nPortCount)
		return -EINVAL;
	
	base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);	
	nValue = *((u32 *)(base + DIODES_CDEP_CONF + ndev->reg_offset));
	
	nPort = (nValue >> (ndev->reg_offset ?
					  DIODES_CDEP_CONF_DOM_SHIFT_GEN3 :
					  DIODES_CDEP_CONF_DOM_SHIFT_GEN4)) &
			      DIODES_CDEP_CONF_DOM_MASK;
	return nPort;
}

static int diodes_ntb_peer_port_idx(struct ntb_dev *ntb, int port)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
        int nPort = 0;	
        u32 nValue;
        

        for (int index = 0; index < ndev->nPortCount; index++) {
        
                base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);	
	        nValue = *((u32 *)(base + DIODES_CDEP_CONF + ndev->reg_offset));
	
	        nPort = (nValue >> (ndev->reg_offset ?
		              DIODES_CDEP_CONF_DOM_SHIFT_GEN3 :
			      DIODES_CDEP_CONF_DOM_SHIFT_GEN4)) &
			      DIODES_CDEP_CONF_DOM_MASK;
 
	        if (nPort == port)
	                return index;
	}

	return -1;
}

/*=============================================================================
 *                         2. Link status operations
 *=============================================================================
 */

static u64 diodes_ntb_link_is_up(struct ntb_dev *ntb, enum ntb_speed *speed, enum ntb_width *width)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	if (speed)
	        *speed = NTB_LNK_STA_SPEED(ndev->link_sta);
	if (width)
	        *width = NTB_LNK_STA_WIDTH(ndev->link_sta);

	return (NTB_LNK_STA_SPEED(ndev->link_sta) != 0 && NTB_LNK_STA_WIDTH(ndev->link_sta) != 0) ? 1 : 0;
}

static int diodes_ntb_link_enable(struct ntb_dev *ntb, enum ntb_speed speed, enum ntb_width width)
{
	return 0;
}

static int diodes_ntb_link_disable(struct ntb_dev *ntb)
{
	return 0;
}

/*=============================================================================
 *                         3. Memory Window operations
 *=============================================================================
 */

static int diodes_ntb_mw_count(struct ntb_dev *ntb, int pidx)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	return ndev->CountMW;
}

static int diodes_ntb_mw_get_align(struct ntb_dev *ntb, int pidx, int widx, resource_size_t *addr_align, resource_size_t *size_align, resource_size_t *size_max)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);

	if (widx >= ndev->CountMW)
		return -EINVAL;
#ifdef _USE_ALUT_
// ALUT
	if (addr_align)
		*addr_align = DIODES_ALUT_PAGE_SIZE * ndev->DividorMW;
	if (size_align)
		*size_align = 1;
	if (size_max)
		*size_max = DIODES_ALUT_PAGE_SIZE * ndev->DividorMW;		
#else
	/* Calculate the BAR index for the given window */	
// DAT	
	int nBar = widx * ndev->DividorMW;
	if (addr_align)
		*addr_align = ndev->xBarLength[nBar];
	if (size_align)
		*size_align = 1;
	if (size_max)
		*size_max = ndev->xBarLength[nBar];	
#endif        
	return 0;
}

#ifndef _USE_ALUT_
static const u32 dat_ctrl_regs[] = {
	DIODES_PCI_DAT_CTRL0, DIODES_PCI_DAT_CTRL1,
	DIODES_PCI_DAT_CTRL2, DIODES_PCI_DAT_CTRL3
};
#endif

static int diodes_ntb_mw_set_trans(struct ntb_dev *ntb, int pidx, int widx, dma_addr_t addr, resource_size_t size)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	// DAT    struct pci_dev *pdev = ndev->ntb.pdev;
	ulong base;
	u32 ctrl;
	

	if (widx >= ndev->CountMW || pidx >= ndev->nPortCount)
		return -EINVAL;
#ifdef _USE_ALUT_		
// ALUT		
        u32 nValue;
        
        if (size > DIODES_ALUT_PAGE_SIZE * ndev->DividorMW)  
                return -EINVAL;

        base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
        if (!base || base == -1UL)
		return -EINVAL;
		
        nValue = upper_32_bits(addr);
        *((u32 *)(base + DIODES_ALUT_DATA_1 + ndev->reg_offset)) = (u32)nValue;
                             
        for (int index = 0; index < ndev->DividorMW; index++) {
        

                nValue = ndev->iDomainNumber;              
                nValue <<= DIODES_ALUT_DATA_DOMAIN_POS;
                nValue &= DIODES_ALUT_DATA_DOMAIN_MASK;
                
                if (upper_32_bits(addr) == 0) 
                        nValue |= DIODES_ALUT_DATA_3DW;                
                nValue |= lower_32_bits(addr) & DIODES_ALUT_DATA_0_ADDRESS_MASK;
                nValue += index * DIODES_ALUT_PAGE_SIZE;
                *((u32 *)(base + DIODES_ALUT_DATA_0 + ndev->reg_offset)) = (u32)nValue;
                
                ctrl = (widx * ndev->DividorMW + index ) & DIODES_ALUT_CTRL_INDEX_MASK;
                ctrl |= DIODES_ALUT_CTRL_WRITE;   
                *((u32 *)(base + DIODES_ALUT_CTRL + ndev->reg_offset)) = (u32)ctrl;
                
                
        }
#else
//DAT
        int nTargetDomain = ndev->iDomainNumber;
        int nMap = widx * ndev->DividorMW;
        
        base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
	if (!base || base == -1UL)
		return -EINVAL;
		
	/* 1. Configure DAT mode, Target Domain and Address Size in PCI Config Space */
	ctrl = *((u32 *)(base + DIODES_PCI_DAT_CTRL0));	      	
	ctrl |= DIODES_DAT_CTRL_EN;
	*((u32 *)(base + DIODES_PCI_DAT_CTRL0)) = ctrl;
	
	ctrl = *((u32 *)(base + dat_ctrl_regs[nMap]));

	ctrl &= ~DIODES_DAT_CTRL_CONF_MASK;
	
	/* Set Target Domain */
	ctrl |= ((nTargetDomain << DIODES_DAT_CTRL_ID_SHIFT) & DIODES_DAT_CTRL_ID_MASK);

	if (ndev->CountMW == 2) {
		
		/* 2. Set Translation Address (BAR 0 MMIO) */		
		if (upper_32_bits(addr) == 0) {
		        /* 32-bit mode (2 MWs) */
		        ctrl &= ~DIODES_DAT_CTRL_64BIT;
		        *((u32 *)(base + dat_ctrl_regs[nMap])) = ctrl;
		        *((u32 *)(base + DIODES_DAT_BTR2 + widx * 8 + ndev->reg_offset)) = lower_32_bits(addr) | 0x1;
		        *((u32 *)(base + DIODES_DAT_BTR3 + widx * 8 + ndev->reg_offset)) = 0;
		
		} else {
		        /* 64-bit mode (2 MWs) */
		        ctrl |= DIODES_DAT_CTRL_64BIT;
		        *((u32 *)(base + dat_ctrl_regs[nMap])) = ctrl;
		        *((u32 *)(base + DIODES_DAT_BTR2 + widx * 8 + ndev->reg_offset)) = lower_32_bits(addr);
		        *((u32 *)(base + DIODES_DAT_BTR3 + widx * 8 + ndev->reg_offset)) = upper_32_bits(addr);
                }
                
		
	} else {
		/* 32-bit mode (4 MWs) */
		ctrl |= DIODES_DAT_CTRL_32BIT;
                *((u32 *)(base + dat_ctrl_regs[nMap])) = ctrl;
                
		/* 2. Set Translation Address (BAR 0 MMIO) */
		/* For 32-bit, bit 0 is often used as an enable/type flag as seen in driver.c */
		*((u32 *)(base + DIODES_DAT_BTR2 + widx * sizeof(u32) + ndev->reg_offset)) = lower_32_bits(addr) | 0x1;	
		
		 
	}

#endif
	return 0;
}

static int diodes_ntb_mw_clear_trans(struct ntb_dev *ntb, int pidx, int widx)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	u32 ctrl;


	if (widx >= ndev->CountMW || pidx >= ndev->nPortCount)
		return -EINVAL;
#ifdef _USE_ALUT_
// ALUT
        base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
        if (!base || base == -1UL)
		return -EINVAL;

        *((u32 *)(base + DIODES_ALUT_DATA_1 + ndev->reg_offset)) = 0;
        *((u32 *)(base + DIODES_ALUT_DATA_0 + ndev->reg_offset)) = 0;
        
        for (int index = 0; index < ndev->DividorMW; index++) {
                ctrl = (widx * ndev->DividorMW + index ) & DIODES_ALUT_CTRL_INDEX_MASK;
                ctrl |= DIODES_ALUT_CTRL_WRITE;   
                *((u32 *)(base + DIODES_ALUT_CTRL + ndev->reg_offset)) = (u32)ctrl;
        }
#else
// DAT
	base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
	if (!base || base == -1UL)
		return -EINVAL;

	int nMap = widx * ndev->DividorMW;

	/* Clear Translation Address registers and reset control register configuration */
	ctrl = *((u32 *)(base + dat_ctrl_regs[nMap]));
	ctrl &= ~DIODES_DAT_CTRL_CONF_MASK;
	*((u32 *)(base + dat_ctrl_regs[nMap])) = ctrl;

	if (ndev->DividorMW == 2) {
		/* 64-bit mode */
		*((u32 *)(base + DIODES_DAT_BTR2 + widx * 8 + ndev->reg_offset)) = 0;
		*((u32 *)(base + DIODES_DAT_BTR3 + widx * 8 + ndev->reg_offset)) = 0;
	} else {
		/* 32-bit mode */
		*((u32 *)(base + DIODES_DAT_BTR2 + widx * sizeof(u32) + ndev->reg_offset)) = 0;
	}
#endif
	return 0;
}

static int diodes_ntb_peer_mw_count(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	return ndev->CountMW;
}

static int diodes_ntb_peer_mw_get_addr(struct ntb_dev *ntb, int widx, phys_addr_t *base, resource_size_t *size)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	
	
	if (widx < ndev->CountMW) {
#ifdef _USE_ALUT_	
//ALUT	

	        if (base)
	                *base = ndev->xBarPhysicalAddr[0] + widx * DIODES_ALUT_PAGE_SIZE * ndev->DividorMW;
	        if (size)
	                *size = DIODES_ALUT_PAGE_SIZE * ndev->DividorMW;
#else	
//  DAT	
                if (ndev->CountMW == NUM_OF_BAR_MW) {
                        if (base)
	                        *base = ndev->xBarPhysicalAddr[widx];
	                if (size)
	                        *size = ndev->xBarLength[widx];
                }
                else {
                        if (base)
	                        *base = ndev->xBarPhysicalAddr[widx * ndev->DividorMW];
	                if (size)
	                        *size = ndev->xBarLength[widx * ndev->DividorMW];
                }
#endif                
	}
	else 
	  return -EINVAL;
	
	return 0;
}

/*=============================================================================
 *                         4. Doorbell operations
 *=============================================================================
 */

static u64 diodes_ntb_db_valid_mask(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	return ndev->dbMask;
}

/* Read the local doorbell status register */
static u64 diodes_ntb_db_read(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);	
	u32 nValue = ndev->db_event & ndev->dbMask;
	return nValue;
}

/* Set local doorbell bits to trigger an interrupt on local domain */
static int diodes_ntb_db_set(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	*((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_DBELL_STS + ndev->reg_offset)) = (u32)db_bits  & ndev->dbMask;
	return 0;
}

/* Clear accumulated doorbell events in software database */
static int diodes_ntb_db_clear(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ndev->db_event &= ~((u32)db_bits  & ndev->dbMask);
	return 0;
}

/* Directly clear doorbell status bits in hardware register */
static int diodes_ntb_db_clear_direct(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	*((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_DBELL_CLR + ndev->reg_offset)) = (u32)db_bits;
	return 0;
}

/* Read local doorbell mask configuration */
static u64 diodes_ntb_db_read_mask(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	u32 nMask = 0;
	nMask = *((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_DBELL_MSK + ndev->reg_offset))  & ndev->dbMask;
	return nMask;
}

/* Disable interrupts for specified local doorbell bits */
static int diodes_ntb_db_set_mask(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	*((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_DBELL_MSK + ndev->reg_offset)) = (u32)db_bits  & ndev->dbMask; 
	return 0;
}

/* Enable interrupts for specified local doorbell bits */
static int diodes_ntb_db_clear_mask(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);	
	*((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_DBELL_MSK_CLR + ndev->reg_offset)) = (u32)db_bits  & ndev->dbMask;	
	return 0;
}

/* Read doorbell status from all active remote peer domains and combine them */
static u64 diodes_ntb_peer_db_read(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	u64 result = 0;
	u32 db_value = 0;
	ulong base;
	
	for (int index = ndev->nPortCount - 1; index >= 0; index--) {
		base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);
		db_value = 0;
		if (base && base != -1UL) {
			db_value = *((u32 *)(base + DIODES_DBELL_STS + ndev->reg_offset)) & ndev->dbMask;
		}
		result <<= DIODES_DBELL_MASK_WIDTH;
		result |= db_value;
	}
	
	return result;
}

/* Set doorbell bits of remote peers to trigger interrupts on peer domains */
static int diodes_ntb_peer_db_set(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	
	for (int index = 0; index < ndev->nPortCount; index++) {
		if (db_bits & ndev->dbMask) {
			base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);
			if (base && base != -1UL) {
				*((u32 *)(base + DIODES_DBELL_STS + ndev->reg_offset)) = (u32)db_bits & ndev->dbMask;
			}
		}
		db_bits >>= DIODES_DBELL_MASK_WIDTH;
	}
	
	return 0;
}

/* Directly clear doorbell status bits of remote peer domains */
static int diodes_ntb_peer_db_clear(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	
	for (int index = 0; index < ndev->nPortCount; index++) {
		if (db_bits & ndev->dbMask) {
			base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);
			if (base && base != -1UL) {
				*((u32 *)(base + DIODES_DBELL_CLR + ndev->reg_offset)) = (u32)db_bits & ndev->dbMask;
			}
		}
		db_bits >>= DIODES_DBELL_MASK_WIDTH;
	}
	
	return 0;
}

/* Read doorbell mask configurations from all active remote peer domains and combine them */
static u64 diodes_ntb_peer_db_read_mask(struct ntb_dev *ntb)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	u64 nMask = 0;
	u32 db_value = 0;
	ulong base;
	
	for (int index = ndev->nPortCount - 1; index >= 0; index--) {
		base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);
		db_value = 0;
		if (base && base != -1UL) {
			db_value = *((u32 *)(base + DIODES_DBELL_MSK + ndev->reg_offset)) & ndev->dbMask;
		}
		nMask <<= DIODES_DBELL_MASK_WIDTH;
		nMask |= db_value;
	}
	
	return nMask;
}

/* Disable doorbell interrupts for specified bits on remote peer domains */
static int diodes_ntb_peer_db_set_mask(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	
	for (int index = 0; index < ndev->nPortCount; index++) {
		if (db_bits & ndev->dbMask) {
			base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);
			if (base && base != -1UL) {
				*((u32 *)(base + DIODES_DBELL_MSK + ndev->reg_offset)) = (u32)db_bits & ndev->dbMask;
			}
		}
		db_bits >>= DIODES_DBELL_MASK_WIDTH;
	}
	
	return 0;
}

/* Enable doorbell interrupts for specified bits on remote peer domains */
static int diodes_ntb_peer_db_clear_mask(struct ntb_dev *ntb, u64 db_bits)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	for (int index = 0; index < ndev->nPortCount; index++) {
		if (db_bits & ndev->dbMask) {
			base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[index]);
			if (base && base != -1UL) {
				*((u32 *)(base + DIODES_DBELL_MSK_CLR + ndev->reg_offset)) = (u32)db_bits & ndev->dbMask;
			}
		}
		db_bits >>= DIODES_DBELL_MASK_WIDTH;
	}
	
	return 0;
}

/*=============================================================================
 *                         5. Interrupt handling
 *=============================================================================
 */

static irqreturn_t diodes_isr(int irq, void *dev)
{
	struct diodes_ntb_dev *ndev = (struct diodes_ntb_dev *)dev;
	u64 db_bits = 0;
	
        /* Read the doorbell status for the current domain */
        db_bits = *((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_DBELL_STS  + ndev->reg_offset ));
        if (!db_bits)
	        return IRQ_NONE;
                
        /* Clear the doorbell status to acknowledge the interrupt */
        diodes_ntb_db_clear_direct(&ndev->ntb, db_bits);

        if (ndev->reg_offset) {

                //workaround first
                if (db_bits & EVT_MASK) {
                        u32 evt = db_bits & EVT_MASK;
                        u32 src_domain = (evt & EVT_DOMAIN_MASK) >> EVT_DOMAIN_POS;
                        u32 sidx = (evt & EVT_TARGET_MASK) >> EVT_TARGET_POS;
                
                        if (evt & EVT_SCRATCHPAD) {
                                // peer write stage 1
                                evt &= OP_MASK;
                                if (evt == OP_WRITE_S1) {
                                        u32 val = *((u32 *)(GET_DOMAIN_BASE(ndev, src_domain) + DIODES_SPAD_BASE + ndev->reg_offset + sidx * sizeof(u32)));
                                        
                                        ulong flags;
                                        spin_lock_irqsave(&ndev->lockScratchpad, flags);
                                        ndev->nScratchpad[sidx] = val;
                                        spin_unlock_irqrestore(&ndev->lockScratchpad, flags);
                                        
                                        // note peer with write stage 2
                                        u32 ack_val = OP_WRITE_S2 | 
                                                      ((ndev->iDomainNumber << EVT_DOMAIN_POS) & EVT_DOMAIN_MASK) |
                                                      ((sidx << EVT_TARGET_POS) & EVT_TARGET_MASK);
                                        ack_val &= EVT_MASK;
                                        *((u32 *)(GET_DOMAIN_BASE(ndev, src_domain) + DIODES_DBELL_STS + ndev->reg_offset)) = ack_val;
                                }
                                // peer write stage 2
                                if (evt == OP_WRITE_S2) {
                                        ndev->fScratchpadReady = true;
                                        wake_up_interruptible(&wqScratchpad);                                
                                }
                        
                                // peer read stage 1
                                if (evt == OP_READ_S1) {
                                
                                        ulong flags;
                                        spin_lock_irqsave(&ndev->lockScratchpad, flags);
                                        *((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_SPAD_BASE + ndev->reg_offset + sidx * sizeof(u32))) = ndev->nScratchpad[sidx];
                                        spin_unlock_irqrestore(&ndev->lockScratchpad, flags);
                                        
                                        // note peer with read stage 2
                                        u32 ack_val = OP_READ_S2 | 
                                                      ((ndev->iDomainNumber << EVT_DOMAIN_POS) & EVT_DOMAIN_MASK) |
                                                      ((sidx << EVT_TARGET_POS) & EVT_TARGET_MASK);
                                        ack_val &= EVT_MASK;
                                        *((u32 *)(GET_DOMAIN_BASE(ndev, src_domain) + DIODES_DBELL_STS + ndev->reg_offset)) = ack_val;
                                }
                        
                                // peer read stage 2
                                if (evt == OP_READ_S2) {
                                        ndev->fScratchpadReady = true;
                                        wake_up_interruptible(&wqScratchpad);                                           
                                }
                        
                        }
                                        
                }
                
                db_bits &=  ndev->dbMask;
                if (db_bits) {
        
                        ndev->db_event |= (u32)db_bits;
                        /* Notify the NTB framework about the doorbell event */
	                ntb_db_event(&ndev->ntb, db_bits);
                }

        } else {
                ndev->db_event |= (u32)db_bits;

	        /* Notify the NTB framework about the doorbell event */
	        ntb_db_event(&ndev->ntb, db_bits);
        }
        
	return IRQ_HANDLED;
}


/*=============================================================================
 *                         6. Scratchpad operations
 *=============================================================================
 */

/* Get the number of local scratchpads supported by the hardware */
static int diodes_ntb_spad_count(struct ntb_dev *ntb)
{
	return NUM_OF_SCRATCHPAD;
}

/* Read from a local scratchpad register */
static u32 diodes_ntb_spad_read(struct ntb_dev *ntb, int idx)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	u32 nValue = 0;
	ulong flags;
	
	if (idx < 0 || idx >= NUM_OF_SCRATCHPAD)
		return 0;
	if (ndev->reg_offset) {
		/* Gen 3 hardware uses a software-shadowed scratchpad array to avoid PCI conflicts */
		spin_lock_irqsave(&ndev->lockScratchpad, flags);	  
		nValue = ndev->nScratchpad[idx];	    
		spin_unlock_irqrestore(&ndev->lockScratchpad, flags);
	} else {
		/* Gen 4 hardware reads directly from physical register mapping */
		nValue = *((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_SPAD_BASE + ndev->reg_offset + idx * sizeof(u32)));
	}
	return nValue;
}

/* Write to a local scratchpad register */
static int diodes_ntb_spad_write(struct ntb_dev *ntb, int idx, u32 val)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong flags;
	
	if (idx < 0 || idx >= NUM_OF_SCRATCHPAD)
		return 0;
	if (ndev->reg_offset) {
		/* Gen 3 hardware writes to the software-shadowed scratchpad array */
		spin_lock_irqsave(&ndev->lockScratchpad, flags);	  
		ndev->nScratchpad[idx] = val;	    
		spin_unlock_irqrestore(&ndev->lockScratchpad, flags);
	} else {
		/* Gen 4 hardware writes directly to physical register mapping */
		*((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_SPAD_BASE + ndev->reg_offset + idx * sizeof(u32))) = val;
	}
	return 0;
}

/* Read from a remote peer domain's scratchpad register */
static u32 diodes_ntb_peer_spad_read(struct ntb_dev *ntb, int pidx, int sidx)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	u32 nValue = 0;
	
	if (pidx >= ndev->nPortCount || sidx >= NUM_OF_SCRATCHPAD || pidx < 0 || sidx < 0)
		return 0;
	if (ndev->reg_offset) {
		/* Gen 3 hardware sends a request doorbell to the peer and waits for its S2 notification */
		base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
		if (!base || base == -1UL)
			return 0;
			
		nValue = OP_READ_S1 | 
				((ndev->iDomainNumber << EVT_DOMAIN_POS) & EVT_DOMAIN_MASK) |
				((sidx << EVT_TARGET_POS) & EVT_TARGET_MASK);
		*((u32 *)(base + DIODES_DBELL_STS + ndev->reg_offset)) = (u32)(nValue & EVT_MASK);
		
		/* Block until peer has processed the read request and responded */
		ndev->fScratchpadReady = false;
		wait_event_interruptible(wqScratchpad, ndev->fScratchpadReady);
		
		nValue =  *((u32 *)(base + DIODES_SPAD_BASE + ndev->reg_offset + sidx * sizeof(u32)));
	} else {
		/* Gen 4 hardware allows direct read from peer domain's mapped registers */
		base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
		if (!base || base == -1UL)
			return 0;
		nValue =  *((u32 *)(base + DIODES_SPAD_BASE + ndev->reg_offset + sidx * sizeof(u32)));
	}
	
	return nValue;
}

/* Write to a remote peer domain's scratchpad register */
static int diodes_ntb_peer_spad_write(struct ntb_dev *ntb, int pidx, int sidx, u32 val)
{
	struct diodes_ntb_dev *ndev = container_of(ntb, struct diodes_ntb_dev, ntb);
	ulong base;
	
	if (pidx >= MAX_NUM_OF_CDEP || sidx >= NUM_OF_SCRATCHPAD || pidx < 0 || sidx < 0)
		return -EINVAL;
	if (ndev->reg_offset) {
		u32 nValue = 0;
		
		/* Gen 3 hardware writes data to its local register first, then notifies peer to pull it */
		*((u32 *)(GET_DOMAIN_BASE(ndev, ndev->iDomainNumber) + DIODES_SPAD_BASE + ndev->reg_offset + sidx * sizeof(u32))) = val;
		
		base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
		if (!base || base == -1UL)
			return -EINVAL;
			
		nValue = OP_WRITE_S1 | 
				((ndev->iDomainNumber << EVT_DOMAIN_POS) & EVT_DOMAIN_MASK) |
				((sidx << EVT_TARGET_POS) & EVT_TARGET_MASK);
		*((u32 *)(base + DIODES_DBELL_STS + ndev->reg_offset)) = (u32)(nValue & EVT_MASK);
		
		/* Block until peer has read the data and acknowledged the transfer */
		ndev->fScratchpadReady = false;
		wait_event_interruptible(wqScratchpad, ndev->fScratchpadReady);
	} else {
		/* Gen 4 hardware allows direct write to peer domain's mapped registers */
		base = GET_DOMAIN_BASE(ndev, ndev->aryPortIndex[pidx]);
		if (!base || base == -1UL)
			return -EINVAL;
		*((u32 *)(base + DIODES_SPAD_BASE + ndev->reg_offset + sidx * sizeof(u32))) = val;    
	}
	  
	return 0;
}


/*=============================================================================
 *                         7. NTB device OPS table
 *=============================================================================
 */

static struct ntb_dev_ops diodes_ntb_ops = {
	.port_number		= diodes_ntb_port_number,
	.peer_port_count	        = diodes_ntb_peer_port_count,
	.peer_port_number	= diodes_ntb_peer_port_number,
	.peer_port_idx		= diodes_ntb_peer_port_idx,
	
	.link_is_up		= diodes_ntb_link_is_up,
	.link_enable		= diodes_ntb_link_enable,
	.link_disable		= diodes_ntb_link_disable,
	
	.mw_count		= diodes_ntb_mw_count,
	.mw_get_align		= diodes_ntb_mw_get_align,
	.mw_set_trans	        = diodes_ntb_mw_set_trans,
	.mw_clear_trans         = diodes_ntb_mw_clear_trans,
	.peer_mw_count		= diodes_ntb_peer_mw_count,
	.peer_mw_get_addr	= diodes_ntb_peer_mw_get_addr,
		
	.db_valid_mask		= diodes_ntb_db_valid_mask,
	.db_read		        = diodes_ntb_db_read,
	.db_set		        = diodes_ntb_db_set,
	.db_clear		= diodes_ntb_db_clear,
	.db_read_mask		= diodes_ntb_db_read_mask,
	.db_set_mask		= diodes_ntb_db_set_mask,
	.db_clear_mask		= diodes_ntb_db_clear_mask,
	
	.peer_db_read		= diodes_ntb_peer_db_read,
	.peer_db_set		= diodes_ntb_peer_db_set,
	.peer_db_clear		= diodes_ntb_peer_db_clear,
	.peer_db_read_mask	= diodes_ntb_peer_db_read_mask,
	.peer_db_set_mask	= diodes_ntb_peer_db_set_mask,
	.peer_db_clear_mask	= diodes_ntb_peer_db_clear_mask,

	.spad_count		= diodes_ntb_spad_count,
	.spad_read		= diodes_ntb_spad_read,
	.spad_write		= diodes_ntb_spad_write,

	.peer_spad_read		= diodes_ntb_peer_spad_read,
	.peer_spad_write 	= diodes_ntb_peer_spad_write,
};



/*=============================================================================
 *                         8. DebugFS operations
 *=============================================================================
 */

static ssize_t diodes_dbgfs_info_read(struct file *filp, char __user *ubuf,
				   size_t count, loff_t *offp)
{
	struct diodes_ntb_dev *ndev = filp->private_data;
	ssize_t ret = 0, off = 0;
	enum ntb_speed speed;
	enum ntb_width width;
	char *strbuf;
	size_t size;
	int i, is_up;

	size = min_t(size_t, count, 0x2000U);
	strbuf = kmalloc(size, GFP_KERNEL);
	if (strbuf == NULL)
		return -ENOMEM;

	off += scnprintf(strbuf + off, size - off,
		"\n\t\tDiodes NTB Device Information:\n\n");

	/* 1. Device Identity */
	off += scnprintf(strbuf + off, size - off, "--- Device Identity ---\n");
	off += scnprintf(strbuf + off, size - off,
		"Domain Number:\t%d\n", ndev->iDomainNumber);
	off += scnprintf(strbuf + off, size - off,
		"Bus Number:\t0x%02x\n", ndev->iBusNumber);
	off += scnprintf(strbuf + off, size - off,
		"Requester ID:\t0x%04x\n", ndev->ReqID);
	off += scnprintf(strbuf + off, size - off,
		"MW Count:\t%d (Order: %d, Dividor: %d)\n\n", ndev->CountMW, MW_ORDER, ndev->DividorMW);

	if (ndev->reg_offset) {
		off += scnprintf(strbuf + off, size - off, "--- Programmed RID Table ---\n");
		for (i = 0; i < 8; i++) {
			u32 val = 0;
			pci_read_config_dword(ndev->ntb.pdev, DIODES_PCI_REG_ID + ndev->reg_offset + sizeof(u32) * i, &val);
			if (val & DIODES_REG_ID_VALID) {
				off += scnprintf(strbuf + off, size - off,
					"RID[%d]:\t0x%04x (Valid)\n", i, val & DIODES_REG_ID_RID_MASK);
			} else {
				off += scnprintf(strbuf + off, size - off,
					"RID[%d]:\t0x%04x (Invalid)\n", i, val & DIODES_REG_ID_RID_MASK);
			}
		}
		off += scnprintf(strbuf + off, size - off, "\n");
	}

	/* 2. Link Status */
	is_up = (int)diodes_ntb_link_is_up(&ndev->ntb, &speed, &width);
	off += scnprintf(strbuf + off, size - off, "--- Link Status ---\n");
	off += scnprintf(strbuf + off, size - off,
		"Link Status:\t%s\n", is_up ? "UP" : "DOWN");
	off += scnprintf(strbuf + off, size - off,
		"Link Speed:\tGen %d\n", speed);
	off += scnprintf(strbuf + off, size - off,
		"Link Width:\tx%d\n\n", width);

	/* 3. Doorbell Status */
	off += scnprintf(strbuf + off, size - off, "--- Doorbell Status ---\n");
	off += scnprintf(strbuf + off, size - off,
		"DB Status:\t0x%08llx\n", diodes_ntb_db_read(&ndev->ntb));
	off += scnprintf(strbuf + off, size - off,
		"DB Mask:\t0x%08llx\n\n", diodes_ntb_db_read_mask(&ndev->ntb));

	/* 4. Scratchpad Values */
	off += scnprintf(strbuf + off, size - off, "--- Scratchpad Values ---\n");
	for (i = 0; i < NUM_OF_SCRATCHPAD; i++) {
		off += scnprintf(strbuf + off, size - off,
			"  SPAD %d:\t0x%08x\n", i, diodes_ntb_spad_read(&ndev->ntb, i));
	}
	off += scnprintf(strbuf + off, size - off, "\n");

	/* 5. BAR Configurations */
	off += scnprintf(strbuf + off, size - off, "--- BAR Configurations ---\n");
	off += scnprintf(strbuf + off, size - off, "BAR 0 (Control):\n");
	off += scnprintf(strbuf + off, size - off,
		"  Phys: 0x%lx, Virt: 0x%lx, Len: %lu\n\n",
		ndev->xBar0PhysicalAddr, ndev->xBar0VirtualAddr, ndev->xBar0Length);

	off += scnprintf(strbuf + off, size - off, "Memory Window BARs:\n");
	for (i = 0; i < NUM_OF_BAR_MW; i++) {
		if (ndev->xBarLength[i] == 0)
			continue;
		int nBar = BAR_MW_START + i;
		off += scnprintf(strbuf + off, size - off,
			"  BAR %d: Phys: 0x%lx, Virt: 0x%lx, Len: %lu\n",
			nBar, ndev->xBarPhysicalAddr[i], ndev->xBarVirtualAddr[i], ndev->xBarLength[i]);
	}
	off += scnprintf(strbuf + off, size - off, "\n");

	/* 6. Port Mapping Table */
	off += scnprintf(strbuf + off, size - off, "--- Port Mapping Table ---\n");
	off += scnprintf(strbuf + off, size - off,
		"Total Peers (nPortCount):\t%d\n", ndev->nPortCount);
	for (i = 0; i < ndev->nPortCount; i++) {
		off += scnprintf(strbuf + off, size - off,
			"  Peer Index [%d] -> Hardware Domain: %d\n", i, ndev->aryPortIndex[i]);
	}
	off += scnprintf(strbuf + off, size - off, "\n");

	ret = simple_read_from_buffer(ubuf, count, offp, strbuf, off);
	kfree(strbuf);

	return ret;
}

static const struct file_operations diodes_dbgfs_info_ops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = diodes_dbgfs_info_read
};

static int diodes_init_dbgfs(struct diodes_ntb_dev *ndev)
{
	char devname[64];

	if (IS_ERR_OR_NULL(dbgfs_topdir)) {
		dev_info(&ndev->ntb.pdev->dev, "Top DebugFS directory absent");
		return PTR_ERR_OR_ZERO(dbgfs_topdir);
	}

	snprintf(devname, 64, "info:%s", pci_name(ndev->ntb.pdev));
	ndev->dbgfs_info = debugfs_create_file(devname, 0400, dbgfs_topdir, ndev, &diodes_dbgfs_info_ops);
	if (IS_ERR(ndev->dbgfs_info)) {
		dev_dbg(&ndev->ntb.pdev->dev, "Failed to create DebugFS node");
		return PTR_ERR(ndev->dbgfs_info);
	}

	dev_dbg(&ndev->ntb.pdev->dev, "NTB device DebugFS node created");

	return 0;
}

static void diodes_deinit_dbgfs(struct diodes_ntb_dev *ndev)
{
	debugfs_remove(ndev->dbgfs_info);
	dev_dbg(&ndev->ntb.pdev->dev, "NTB device DebugFS node discarded");    
}

/*=============================================================================
 *                         9. Basic PCIe device initialization
 *=============================================================================
 */

/**
 * diodes_get_root_port_rid - Automatically find the upstream Root Port RID
 * @pdev: The PCI device
 *
 * This function walks up the PCI device hierarchy until it finds the root port
 * (the bridge device directly connected to the root PCI bus) and returns its RID.
 */
static u16 diodes_get_root_port_rid(struct pci_dev *pdev)
{
	struct pci_dev *curr = pdev;

	while (curr->bus && curr->bus->self && !pci_is_root_bus(curr->bus))
		curr = curr->bus->self;

	return pci_dev_id(curr);
}

void FillCapturedBusNumberTable(struct diodes_ntb_dev *ndev, int nTargetDomain, int nSourceDomain, int nBusNumber)
{
	u32 nValue = 0;
	nValue = *((u32 *)(GET_DOMAIN_BASE(ndev, nTargetDomain) + DIODES_CAPTURED_BUS_NUM_REG + ndev->reg_offset));
	nValue &=  ~(0xFF << ((nSourceDomain % 4) * 8));
	nValue |= (nBusNumber & 0x000000FF) << ((nSourceDomain % 4) * 8);
	*((u32 *)(GET_DOMAIN_BASE(ndev, nTargetDomain) + DIODES_CAPTURED_BUS_NUM_REG + ndev->reg_offset)) = nValue;
}

/*=============================================================================
 *                         10. PCI lifecycle functions
 *=============================================================================
 */

static int diodes_pci_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct diodes_ntb_dev *ndev;
	int result = 0;
	u32 nValue = 0;
	ulong base;
	
	dev_dbg(&pdev->dev, "Probe NTB device");
	
	/* Allocate private device structure */
	ndev = kmalloc(sizeof(struct diodes_ntb_dev), GFP_KERNEL);
	if (!ndev) {
		dev_alert(&pdev->dev, "kmalloc fail\n");
		return -ENOMEM;
	}
	memset(ndev, 0, sizeof(*ndev));
	
	ndev->ntb.pdev = pdev;	
        pci_set_drvdata(pdev, ndev);

	/* Determine register offset based on PCIe generation */
	if (pdev->device == DIODES_DEVICE_ID_C124 ||
	    pdev->device == DIODES_DEVICE_ID_C016 ||
	    pdev->device == DIODES_DEVICE_ID_C232 ||
	    pdev->device == DIODES_DEVICE_ID_3232 ||
	    pdev->device == DIODES_DEVICE_ID_C008)
		ndev->reg_offset = DIODES_GEN3_REG_OFFSET;
	else
		ndev->reg_offset = 0;
	
	/* Read CDEP configuration to get domain and bus numbers */
	pci_read_config_dword(pdev, DIODES_CDEP_CONF + ndev->reg_offset, &nValue);	
	ndev->iDomainNumber = (nValue >> (ndev->reg_offset ?
					  DIODES_CDEP_CONF_DOM_SHIFT_GEN3 :
					  DIODES_CDEP_CONF_DOM_SHIFT_GEN4)) &
			      DIODES_CDEP_CONF_DOM_MASK;
	ndev->iBusNumber = nValue & DIODES_CDEP_CONF_BUS_MASK;
	
	
	/* Enable the PCI device */
	if (pci_enable_device(pdev)) {
		dev_alert(&pdev->dev, "failed pci_enable_device\n");
		result = -EIO;
		goto end;
	}
        
	/* Enable bus mastering */
	pci_set_master(pdev);
		
	/* Request PCI memory/IO regions */
	result = pci_request_regions(pdev, PSCGRANDE_NAME);
	if (IS_ERR_VALUE((ulong)result)) {
		dev_alert(&pdev->dev, "failed pci_request_regions\n");
		result = -EIO;
		goto enable_device_err;
	}
	
	/* Configure DMA mask (try 64-bit first, fallback to 32-bit) */
        if (ndev->reg_offset || DMA_32_ONLY) {
                // Configure DMA mask 32-bit only
	        result = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	        if (IS_ERR_VALUE((ulong)result)) {
	                goto request_regions_err;
	        }
        } else {
                /* Configure DMA mask (try 64-bit first, fallback to 32-bit) */
                result = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
	        if (IS_ERR_VALUE((ulong)result)) {
	                dev_warn(&pdev->dev, "64-bit DMA is not supported, to try 32-bit\n");
	                result = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	                if (IS_ERR_VALUE((ulong)result)) {
	                        goto request_regions_err;
	                }
	        }
        }

	/* Map BAR 0 (control registers) and set up CDEP base addresses */
	ndev->xBar0PhysicalAddr = pci_resource_start(pdev, 0);
	ndev->xBar0Length = pci_resource_len(pdev, 0);
	if (ndev->xBar0Length != 0) {
		ndev->xBar0VirtualAddr = (ulong)ioremap(ndev->xBar0PhysicalAddr, ndev->xBar0Length);

                /* Map CDEP virtual addresses based on Gen 3 or Gen 4 hardware offsets */
                if (ndev->reg_offset) {
                        /* Gen 3 supports up to 12 CDEPs across 6 tiles */
                        // tile 0
		        ndev->pMemBasedCdep[0] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP0_OFFSET);
			ndev->pMemBasedCdep[1] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP1_OFFSET);
			// tile 1
			ndev->pMemBasedCdep[2] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP2_OFFSET);
			ndev->pMemBasedCdep[3] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP3_OFFSET);
			// tile 2
			ndev->pMemBasedCdep[4] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP4_OFFSET);
			ndev->pMemBasedCdep[5] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP5_OFFSET);
			// tile 3
			ndev->pMemBasedCdep[6] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP6_OFFSET);
			ndev->pMemBasedCdep[7] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP7_OFFSET);
			// tile 4
			ndev->pMemBasedCdep[8] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP8_OFFSET);
			ndev->pMemBasedCdep[9] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP9_OFFSET);
			// tile 5
			ndev->pMemBasedCdep[10] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP10_OFFSET);
			ndev->pMemBasedCdep[11] = (ndev->xBar0VirtualAddr + DIODES_GEN3_CDEP11_OFFSET);

                        for (int i = 0; i < 12; i++) {
			        FillCapturedBusNumberTable(ndev, i, ndev->iDomainNumber, ndev->iBusNumber);
			}
			
                } else {
                        /* Gen 4 supports up to 6 CDEPs */
		        ndev->pMemBasedCdep[0] = (ndev->xBar0VirtualAddr + DIODES_CDEP0_OFFSET);
		        ndev->pMemBasedCdep[1] = (ndev->xBar0VirtualAddr + DIODES_CDEP1_OFFSET);
		        ndev->pMemBasedCdep[2] = (ndev->xBar0VirtualAddr + DIODES_CDEP2_OFFSET);
		        ndev->pMemBasedCdep[3] = (ndev->xBar0VirtualAddr + DIODES_CDEP3_OFFSET);
		        ndev->pMemBasedCdep[4] = (ndev->xBar0VirtualAddr + DIODES_CDEP4_OFFSET);
		        ndev->pMemBasedCdep[5] = (ndev->xBar0VirtualAddr + DIODES_CDEP5_OFFSET);				
				        
		        for (int i = 0; i < 6; i++)
			        FillCapturedBusNumberTable(ndev, i, ndev->iDomainNumber, ndev->iBusNumber);
		}
	}
	
	ndev->nPortCount = 0;
	for (int index = 0; index < MAX_NUM_OF_CDEP; index++) {
	        base = GET_DOMAIN_BASE(ndev, index);
	        if (base != 0 && ((long)base) != -1) {
	                nValue = (*((u32 *)(base + DIODES_PCI_ID)) );
	                dev_dbg(&pdev->dev, "DIODES_PCI_ID =  %08x\n", nValue);
	                              	                
	                if ( (*((u32 *)(base + DIODES_PCI_ID)) & 0x0000FFFF) == DIODES_VENDOR_ID) {
	                        nValue = *((u32 *)(base + DIODES_CDEP_CONF + ndev->reg_offset));
	                        if ( ndev->iDomainNumber != ((nValue >> (ndev->reg_offset ?
					  DIODES_CDEP_CONF_DOM_SHIFT_GEN3 :
					  DIODES_CDEP_CONF_DOM_SHIFT_GEN4)) &
			                  DIODES_CDEP_CONF_DOM_MASK) ) {
	                
	                              ndev->aryPortIndex[ndev->nPortCount] = index;	                
	                              ndev->nPortCount++;  // total count of CDEPs
	                        }
	                }
	        }
	}

	/* Map Memory Window BARs (Only BAR 2/3 is mapped for ALUT mode; BAR 4/5 is unused) */
	ndev->CountMW = 0;
	for (int index = 0; index < NUM_OF_BAR_MW; index++) {
		int nBar = BAR_MW_START + index;
		ndev->xBarPhysicalAddr[index] = pci_resource_start(pdev, nBar);
		ndev->xBarLength[index] = pci_resource_len(pdev, nBar);
		if (ndev->xBarLength[index] != 0) {
			ndev->xBarVirtualAddr[index] = (ulong)ioremap(ndev->xBarPhysicalAddr[index], ndev->xBarLength[index]);			
			ndev->CountMW++;
			
		}
	}
	ndev->DividorMW = NUM_OF_BAR_MW / ndev->CountMW;
#ifdef _USE_ALUT_
	/* Configure memory window division settings for ALUT */
	{
		int mw_count = 1 << MW_ORDER;
		ndev->DividorMW = NUM_OF_MW / mw_count;
		ndev->CountMW = mw_count;
	}
#endif	


	/* Set up Requester ID verification - Abandon hardware capture, auto-detect root port RID */
	ndev->ReqID = diodes_get_root_port_rid(pdev); 
	
	/* Read Link Control/Status capability */
	nValue = 0;
	result = pcie_capability_read_dword(pdev, PCI_EXP_LNKCTL, &nValue);
	if (IS_ERR_VALUE((ulong)result)) {
	        dev_alert(&pdev->dev, "failed request_irq\n");
		result = -EIO;
		goto enable_device_err;
	}
	
	ndev->link_sta = nValue;
	ndev->db_event = 0; 
	
	/* Request interrupt line (Gen 4 devices use MSI; Gen 3 devices fall back to Legacy INTx) */
	bool use_msi = (ndev->reg_offset == 0);
	
	if (use_msi) {
		result = pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_MSI);
		if (result < 0) {
			dev_warn(&pdev->dev, "Failed to allocate MSI vector, falling back to Legacy INTx\n");
			use_msi = false;
		}
	}

	if (!use_msi) {
		result = pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_INTX);
		if (result < 0) {
			dev_err(&pdev->dev, "Failed to allocate Legacy IRQ vector\n");
			goto enable_device_err;
		}
	}

	int irq = pci_irq_vector(pdev, 0);
	u32 irq_flags = use_msi ? 0 : IRQF_SHARED;

	result = request_irq(irq, diodes_isr, irq_flags, PSCGRANDE_NAME, ndev);
	if (IS_ERR_VALUE((ulong)result)) {
		dev_alert(&pdev->dev, "failed request_irq\n");
		result = -EIO;
		goto free_irq_vectors_err;
	} else {
		dev_alert(&pdev->dev, "request_irq succeeded. irq = %d (%s)\n",
		          irq, use_msi ? "MSI" : "Legacy");
	}
	
	/* Initialize the rest of NTB device structure and register it with the NTB core */
	ndev->ntb.ops = &diodes_ntb_ops;
	ndev->ntb.topo = NTB_TOPO_SWITCH;

	result = ntb_register_device(&ndev->ntb);
	if (result != 0) {
		dev_err(&ndev->ntb.pdev->dev, "Failed to register NTB device");
		goto register_device_err;
	}

	dev_dbg(&ndev->ntb.pdev->dev, "NTB device successfully registered");

	spin_lock_init(&ndev->db_event_lock);	
	spin_lock_init(&ndev->lockScratchpad);
	ndev->fScratchpadReady = false;
	
	/* Set up DebugFS information node */
	(void)diodes_init_dbgfs(ndev);
	
	
	base = GET_DOMAIN_BASE(ndev, ndev->iDomainNumber);
#ifdef _USE_ALUT_	
	// ALUT
	// make BAR 2/3 in one	
	*((u32 *)(base + DIODES_PCI_DAT_CTRL0 + ndev->reg_offset)) = (u32)DIODES_DAT_CTRL_64BIT;
#endif	
	
	/* Set Register ID for Gen 3 hardware and patch something */
	if (ndev->reg_offset) {
	
	        struct pci_dev *curr = pdev;
	        int reg_idx = 0;

	        // 1. Program RIDs from the parent device up to the RC
	        while (curr->bus && curr->bus->self) {
	                curr = curr->bus->self;
	                u16 rid = pci_dev_id(curr);
	                nValue = (rid & DIODES_REG_ID_RID_MASK) | DIODES_REG_ID_VALID;
	                pci_write_config_dword(pdev, DIODES_PCI_REG_ID + ndev->reg_offset + sizeof(u32) * reg_idx, nValue);
	                reg_idx++;
	                if (pci_is_root_bus(curr->bus)) {
	                        break;
	                }
	        }

	        // 2. Program the module parameter RID
	        nValue = (RID & DIODES_REG_ID_RID_MASK) | DIODES_REG_ID_VALID;
	        pci_write_config_dword(pdev, DIODES_PCI_REG_ID + ndev->reg_offset + sizeof(u32) * reg_idx, nValue);
	        reg_idx++;

	        // 3. Program RID = 0
	        nValue = DIODES_REG_ID_VALID;
	        pci_write_config_dword(pdev, DIODES_PCI_REG_ID + ndev->reg_offset + sizeof(u32) * reg_idx, nValue);
	        reg_idx++;

	        // 4. Clear the rest of the slots
	        for (; reg_idx < 8; reg_idx++) {
	                pci_write_config_dword(pdev, DIODES_PCI_REG_ID + ndev->reg_offset + sizeof(u32) * reg_idx, 0);
	        }
	        
	        ndev->dbMask = DIODES_DBELL_MASK;
	        
		if (base && base != -1UL) {
			*((u32 *)(base + DIODES_DBELL_MSK + ndev->reg_offset)) = (u32)(~DIODES_GEN3_DBELL_MASK);
		}
	        
	} else {
		ndev->dbMask = DIODES_DBELL_MASK;
	}
	
        goto end;
		
register_device_err:
	free_irq(pci_irq_vector(pdev, 0), ndev);
free_irq_vectors_err:
	pci_free_irq_vectors(pdev);
enable_device_err:
	pci_disable_device(pdev);
request_regions_err:
	pci_release_regions(pdev);
end:
	if (IS_ERR_VALUE((ulong)result)) {		
		kfree(ndev);
	}
	return result;
}

static void diodes_pci_remove(struct pci_dev *pdev)
{
	struct diodes_ntb_dev *ndev = pci_get_drvdata(pdev);

#ifdef _USE_ALUT_
        for (int index = 0; index < DIODES_ALUT_NUM_OF_ENTRIES; index++) {
                pci_write_config_dword(pdev, DIODES_ALUT_DATA_1 + ndev->reg_offset, 0);
                pci_write_config_dword(pdev, DIODES_ALUT_DATA_0 + ndev->reg_offset, 0);
                pci_write_config_dword(pdev, DIODES_ALUT_CTRL + ndev->reg_offset,
                        (index & DIODES_ALUT_CTRL_INDEX_MASK) | DIODES_ALUT_CTRL_WRITE);
        }
#else 
	/* Disable Direct Address Translation (DAT) control register settings */
	{
		u32 ctrl = 0;
		pci_read_config_dword(pdev, DIODES_PCI_DAT_CTRL0, &ctrl);
		ctrl &= ~DIODES_DAT_CTRL_EN;
		pci_write_config_dword(pdev, DIODES_PCI_DAT_CTRL0, ctrl);
	}
#endif	

	/* Deinitialize DebugFS info node */
	diodes_deinit_dbgfs(ndev);

	/* Unregister the NTB device from NTB core */
	ntb_unregister_device(&ndev->ntb);
	dev_dbg(&ndev->ntb.pdev->dev, "NTB device unregistered\n");

	/* Free allocated interrupt line */
	free_irq(pci_irq_vector(pdev, 0), ndev);

	/* Free IRQ vectors */
	pci_free_irq_vectors(pdev);

	/* Unmap BAR 0 (control registers) virtual address space */
	iounmap((void *)ndev->xBar0VirtualAddr);

	/* Unmap all mapped Memory Window BARs (BAR2/3) virtual address space */
	for (int i = 0; i < NUM_OF_BAR_MW; i++) {
		if (ndev->xBarVirtualAddr[i])
			iounmap((void *)ndev->xBarVirtualAddr[i]);
	}

	/* Release requested PCI memory/IO regions */
	pci_release_regions(pdev);

	/* Disable the PCI device */
	pci_disable_device(pdev);

	/* Free private device structure */
	kfree(ndev);
}

/* PCI Device ID Table mapping vendor/device IDs to driver */
static const struct pci_device_id diodes_pci_tbl[] = {
	/* Gen 4 Devices */
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_4004, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_4106, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_4208, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_4316, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_4424, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_4532, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	/* Gen 3 Devices */
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_C008, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_C124, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_C016, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_C232, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{ DIODES_VENDOR_ID, DIODES_DEVICE_ID_3232, PCI_ANY_ID, PCI_ANY_ID, DIODES_CDEP_CLASS_ID, DIODES_CLASS_MASK },
	{0}
};
MODULE_DEVICE_TABLE(pci, diodes_pci_tbl);

static struct pci_driver diodes_pci_driver = {
	.name		= KBUILD_MODNAME,
	.probe		= diodes_pci_probe,
	.remove		= diodes_pci_remove,
	.id_table	= diodes_pci_tbl,
};

/*=============================================================================
 *                         11. Driver entry/exit functions
 *=============================================================================
 */

static int __init diodes_pci_driver_init(void)
{
	int ret;
	
	/* Create the main DebugFS directory for the driver */
	if (debugfs_initialized())
	    dbgfs_topdir = debugfs_create_dir(KBUILD_MODNAME, NULL);

	/* Register the PCI driver structure */
	ret = pci_register_driver(&diodes_pci_driver);
	if (ret) 
	    debugfs_remove_recursive(dbgfs_topdir);
	return ret;
}
module_init(diodes_pci_driver_init);

static void __exit diodes_pci_driver_exit(void)
{
	
	/* Unregister the PCI driver structure */
	pci_unregister_driver(&diodes_pci_driver);
	
	/* Remove the DebugFS directory recursively */
	debugfs_remove_recursive(dbgfs_topdir);
}
module_exit(diodes_pci_driver_exit);
