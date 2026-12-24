# coding=utf-8
import unittest
import support  # noqa: F401
import prometheus


def feed(*chunks):
    buf = prometheus.Buffer(split_chars='\n', end_chars='\r')
    packets = list()
    for chunk in chunks:
        buf.parse(chunk)
        while True:
            packet = buf.pop()
            if packet is None:
                break
            packets.append((packet.packet, packet.args))
    return packets


class WellFormedInput(unittest.TestCase):
    """
    The wire behaviour that has to stay the same
    """
    def test_frames(self):
        self.assertEqual(feed(b'cap\r\n'), [(b'cap', b'')])
        self.assertEqual(feed(b'a\r\nb\r\n'), [(b'a', b''), (b'b', b'')])
        self.assertEqual(feed(b'\na\r\n'), [(b'a', b'')])
        self.assertEqual(feed(b'e\rvalue=1&x=2\n'), [(b'e', b'value=1&x=2')])
        self.assertEqual(feed('cap\r\n'), [(b'cap', b'')])

    def test_end_char_without_split_char(self):
        self.assertEqual(feed(b'cap\r'), [(b'cap', b'')])
        self.assertEqual(feed(b'cap\r', b'\n', b'b\r\n'), [(b'cap', b''), (b'b', b'')])
        self.assertEqual(feed(b'\r', b'cap\r\n')[-1], (b'cap', b''))

    def test_command_split_between_reads(self):
        self.assertEqual(feed(b'c', b'a', b'p\r\n'), [(b'cap', b'')])
        self.assertEqual(feed(b'cap', b'\r\n'), [(b'cap', b'')])

    def test_long_garbage_is_pruned(self):
        buf = prometheus.Buffer(split_chars='\n', end_chars='\r')
        for _ in range(50):
            buf.parse(b'x' * 100)
        self.assertLess(len(buf.packetBuffer), 600)


class Fragments(unittest.TestCase):
    def test_arguments_split_between_reads(self):
        self.assertEqual(feed(b'e\rvalue=he', b'llo\n', b'cap\r\n'), [(b'e', b'value=hello'), (b'cap', b'')])

    def test_frame_longer_than_one_tcp_read(self):
        frame = b'e\rvalue=' + b'x' * 300 + b'\n'
        chunks = [frame[i:i + 100] for i in range(0, len(frame), 100)]
        self.assertEqual(feed(*chunks), [(b'e', b'value=' + b'x' * 300)])

    def test_line_without_end_char_does_not_corrupt_the_next_command(self):
        self.assertEqual(feed(b'cap\n', b'version\r\n'), [(b'version', b'')])


if __name__ == '__main__':
    unittest.main()
