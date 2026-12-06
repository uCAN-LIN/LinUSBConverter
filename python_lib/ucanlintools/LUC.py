import serial
import time
import threading
import logging

logger = logging.getLogger()


class LINFrame:
    """LIN Frame class.
        

    Attributes
    ----------
    id: int 
        frame id
    data: bytearray
        frame data as byte array
    timestamp: int or None
        frame start in ms, 0-59999 (wraps every 60 s), when timestamps are
        enabled with enableTimestamps() (firmware 3.10 and later), else None
    """
    id = 0
    data = bytearray()
    timestamp = None


class LUC:

    def __def_frame_rx_handler(self, f):
        pass

    def __def_new_frame_rx_handler(self, f):
        pass

    def __init__(self, com, timeout=0.02, baudrate=9600):
        self.lastframes = {}
        self.currentframes = {}
        self.ser = serial.Serial(com, timeout=timeout, baudrate=baudrate)
        if self.ser is None:
            raise NameError('SerialPortNotPresent')
        self.ser.reset_output_buffer()
        self.ser.reset_input_buffer()

        self.__rx_byte_thread_handler = threading.Thread(target=self.__rxThread, args=())
        self.__rx_frame_thread_handler = threading.Thread(target=self.__newFrameProcess, args=())
        self.__uart_buffer = ''
        # Guards __uart_buffer: the byte thread appends, the frame thread consumes.
        self.__buffer_lock = threading.Lock()
        self._stop_event = threading.Event()
        # Guards serial writes; writes may come from the main thread and from
        # rx handlers (which run in the frame-processing thread).
        self.__serial_lock = threading.Lock()
        # True once enable() has started the rx thread. While running, the rx
        # thread owns all reads, so command methods must not call readline().
        self.__running = False
        # True once the port has been closed, so disable()/__del__ are idempotent.
        self.__closed = False
        self.frame_rx_handler = self.__def_frame_rx_handler
        self.new_frame_rx_handler = self.__def_new_frame_rx_handler

    def set_frame_rx_handler(self, rx_handler):
        """Sets handler for frame reception, will be called after any frame reception.
        
        Parameters
        ----------  
            rx_handler : function handler, with LINFrame argument 
        """

        self.frame_rx_handler = rx_handler

    def set_new_frame_rx_handler(self, rx_handler):
        """Sets handler for frame reception, will be called only when there is diffrent data on frame received.

        Parameters
        ----------  
            rx_handler : function handler, with LINFrame argument 
        
        """
        self.new_frame_rx_handler = rx_handler

    def flushData(self, data):
        with self.__serial_lock:
            self.ser.write(data)
        logger.info(data)

    def __command(self, data, expected):
        """Send a command and confirm its reply.

        While the converter is running (after enable()) the rx thread owns all
        serial reads, so the reply cannot be read here without racing it; in
        that case the command is written and True is returned. Before enable()
        the reply is read and compared against the expected response string.
        """
        self.flushData(data)
        if self.__running:
            return True
        # Frames already on the bus (monitor, or slave mode without rows on
        # firmware 3.10) can arrive before the reply: skip them.
        for _ in range(50):
            line = self.ser.readline().decode("utf-8", "replace")
            if not line.startswith('t'):
                return line == expected
        return False

    def requestFirmwareVersion(self):
        self.flushData(b'v\r')
        line = self.ser.readline().decode("utf-8")
        return line.replace("v", "").replace("\r", "")

    def openAsMaster(self):
        """Open LIN Converter in Master mode"""
        return self.__command(b'O\r', '\r')

    def lowSpeed(self):
        """LIN low speed"""
        return self.__command(b'S2\r', '\r')

    def highSpeed(self):
        """LIN high speed"""
        return self.__command(b'S1\r', '\r')

    def openAsSlave(self):
        """Open LIN Converter in slave mode"""
        return self.__command(b'L\r', '\r')

    def openAsMonitor(self):
        """Open LIN Converter in monitor mode"""
        return self.__command(b'l\r', '\r')

    def setChecksum(self, mode):
        """Checksum type: 'enhanced' (LIN 2.x, default), 'classic' (LIN 1.x)
        or 'auto' (received frames may use either, sent frames are enhanced;
        firmware 3.10 and later). Kept until power off."""
        cmd = {'enhanced': b'r30\r', 'classic': b'r31\r', 'auto': b'r32\r'}[mode]
        return self.__command(cmd, 'Z\r')

    def enableTimestamps(self, enable=True):
        """Add the frame start time in ms (0-59999) to every received frame,
        as LINFrame.timestamp. Firmware 3.10 and later. Kept until power off."""
        return self.__command(b'Z1\r' if enable else b'Z0\r', '\r')

    def close(self):
        """Close LIN connection"""
        return self.__command(b'C\r', '\r')

    def addTransmitFrameToTable(self, id, data):
        """Add a transmit frame to the LIN Converter table.

        In master/slave mode this registers the frame in the schedule table.
        In monitor mode it transmits the frame immediately on the bus.

        Parameters
        ----------
            id : int
                LIN frame id (0..0x3F)
            data : bytes-like or int
                Frame payload. Pass bytes (e.g. b'\\x22\\x33'); an int is
                accepted and encoded as a big-endian byte string.
        """
        return self.__command(self._format_transmit_line(id, data), 'z\r')

    @staticmethod
    def _format_transmit_line(id, data):
        """Build the 't' transmit command bytes for a frame.

        Returns the SLCAN line, e.g. b't00122233\\r' for id=1, data=b'\\x22\\x33'.
        """
        if isinstance(data, int):
            data_str = format(data, 'x')
            if len(data_str) % 2:
                data_str = '0' + data_str
        else:
            data_str = bytes(data).hex()
        data_len = len(data_str) // 2
        line = ('t0' + format(id, '02x') + str(data_len) + data_str + '\r')
        return line.encode()

    def addReceptionFrameToTable(self, id, len):
        """Add a reception header to the LIN Converter table"""
        line = ('r0' + format(id, '02x') + str(len) + '\r')
        return self.__command(line.encode(), 'z\r')

    def enable(self):
        """Enable frame sending"""
        self.__running = True
        self.flushData(b'r1ff0\r')
        # r = (self.ser.readline().decode("utf-8") == 'z\r')
        self.__rx_byte_thread_handler.start()
        self.__rx_frame_thread_handler.start()
        return 1

    def disable(self):
        """Stop reception.

        Idempotent: safe to call more than once and after deInitSerial().
        """
        if self.__closed:
            return False

        if self.__rx_byte_thread_handler.is_alive():
            self._stop_event.set()
            self.__rx_byte_thread_handler.join()
            self.__rx_frame_thread_handler.join()

        # rx thread has stopped, so this method can safely read the reply again
        self.__running = False

        time.sleep(0.010)

        # Discard any received frames still buffered so the reply read below is
        # not contaminated by them.
        self.ser.reset_input_buffer()
        self.flushData(b'r2ff0\r')
        return self.ser.readline().decode("utf-8") == 'z\r'

    def __isStartingChar(self, c):
        return (c == 't') or (c == 'r')

    def __rxThread(self):
        while True:
            if self._stop_event.is_set():
                break

            while self.ser.in_waiting > 0:
                cc = self.ser.read(self.ser.in_waiting).decode('ascii', 'replace')
                with self.__buffer_lock:
                    self.__uart_buffer += cc
            time.sleep(0.001)

    def __newFrameProcess(self):
        while True:
            if self._stop_event.is_set():
                break
            f = self.__waitForFrame()
            if f is not None:
                self.frame_rx_handler(f)
                if (self.currentframes.get(f.id) is None) or (self.currentframes[f.id] != f.data):
                    self.currentframes[f.id] = f.data
                    self.new_frame_rx_handler(f)

    def __waitForFrame(self):
        while True:
            if self._stop_event.is_set():
                return None

            # Take one CR-terminated line off the buffer, keeping whatever
            # follows it: several frames often arrive in one USB read.
            with self.__buffer_lock:
                end = self.__uart_buffer.find('\r')
                if end == -1:
                    if len(self.__uart_buffer) > 1000:      # no terminator: garbage
                        self.__uart_buffer = ''
                    line = None
                else:
                    line = self.__uart_buffer[:end]
                    self.__uart_buffer = self.__uart_buffer[end + 1:]

            if line is None:
                time.sleep(0.001)
                continue

            lf = self._parse_frame_line(line)
            if lf is not None:
                return lf

    @staticmethod
    def _parse_frame_line(line):
        """Parse a received 't0<id><len><data>[<timestamp>]' line into a LINFrame.

        Command replies ('z', 'Z', BEL) sharing the line are skipped. Returns
        None for anything that is not a well-formed frame.
        """
        start = line.find('t')
        if start == -1:
            return None
        s = line[start:]
        if len(s) < 5:
            return None
        try:
            fid = int(s[2:4], 16)
            n = int(s[4], 16)
            data = bytes.fromhex(s[5:5 + 2 * n])
        except ValueError:
            return None
        if len(data) != n:
            return None
        lf = LINFrame()
        lf.id = fid
        lf.data = data
        rest = s[5 + 2 * n:]
        if len(rest) == 4:
            try:
                lf.timestamp = int(rest, 16)
            except ValueError:
                pass
        return lf

    def deInitSerial(self):
        """Close the serial port. Idempotent: safe to call more than once."""
        if self.__closed:
            return
        self.__closed = True
        try:
            self.ser.flush()
        except Exception:
            pass
        self.ser.close()

    def isRunning(self):
        """Simple function that returns true if rx thread is alive. Useful for implementation of exception and
        interruption (like KeyboardInterrupt) handling in scripts using LUC object.
        """
        return self.__rx_byte_thread_handler.is_alive()

    def __del__(self):
        try:
            self.disable()
        except Exception:
            pass
        try:
            self.deInitSerial()
        except Exception:
            pass
