/* i.MX6SX M4-local workspace inside its existing reserved DDR window. */
MEMORY
{
  m_ipc_buffers (RW) : ORIGIN = 0x9FF81000, LENGTH = 0x0007F000
}
SECTIONS
{
  .shm_ipc_buffers (NOLOAD) :
  {
    . = ALIGN(64);
    *(.shm_ipc_buffers)
    . = ALIGN(64);
  } > m_ipc_buffers
}
ASSERT(ORIGIN(m_ipc_buffers) >= ORIGIN(m_data) + LENGTH(m_data), "IPC workspace overlaps M4 data")
ASSERT(ORIGIN(m_ipc_buffers) + LENGTH(m_ipc_buffers) <= 0xA0000000, "IPC workspace exceeds M4 firmware reservation")
