"""Cursor rendering against real Win32 GDI, only on synthetic memory bitmaps.

Never captures the screen, moves the pointer, changes a display or opens a UI.
"""
import ast
import ctypes as C
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import numpy as np

ROOT=Path(__file__).resolve().parents[1]/'host'
source=(ROOT/'g32_console.py').read_text(encoding='utf-8-sig')
section=source.split('# ---------- 鼠标光标合成 ----------',1)[1].split('# ---------- 虚拟显示器',1)[0]
ns={'ctypes':C,'sys':sys,'np':np}
exec(compile(section,'production cursor compositor','exec'),ns)
cap=next(n for n in ast.parse(source).body if isinstance(n,ast.ClassDef) and n.name=='DesktopCapture')
exec(compile(ast.Module(body=[cap],type_ignores=[]),'production capture','exec'),ns)

class CursorTests(unittest.TestCase):
    def test_mask_truth_table_and_clipping(self):
        color=np.zeros((1,4,4),np.uint8);color[0,1:4:2,:3]=255
        mask=np.array([0,0,255,255],np.uint8).reshape(1,4,1)
        dst=np.full((3,8,4),79,np.uint8);before=dst.copy()
        ns['_blend_cursor_bitmap'](dst,(color,mask,0,0),2,1)
        np.testing.assert_array_equal(dst[1,2:6,0],[0,255,79,176])
        np.testing.assert_array_equal(dst[:,:,3],before[:,:,3])
        for x,y in [(-2,-1),(-2,1),(7,1),(2,3),(-10,0)]:
            a=np.full((3,8,4),79,np.uint8);ns['_blend_cursor_bitmap'](a,(color,mask,0,0),x,y)
            for yy in range(3):
                for xx in range(8):
                    expected=((79&int(mask[0,xx-x,0]))^int(color[0,xx-x,0])) if yy==y and 0<=xx-x<4 else 79
                    self.assertEqual(a[yy,xx,0],expected)

    def test_premultiplied_alpha_not_multiplied_twice(self):
        color=np.array([[[10,50,100,128],[0,0,0,0]]],np.uint8)
        dst=np.full((1,2,4),80,np.uint8)
        ns['_blend_cursor_bitmap'](dst,(color,None,0,0),0,0)
        np.testing.assert_array_equal(dst[0,0],[50,90,140,80])
        np.testing.assert_array_equal(dst[0,1],[80]*4)

    def test_gdi_fallback_uses_writable_copy_and_cursor(self):
        raw=bytes([35]*4*6*4);obj=ns['DesktopCapture'](1,lambda _:None)
        obj._cam=None;obj._sct=SimpleNamespace(grab=lambda _:SimpleNamespace(bgra=raw,height=4,width=6))
        obj._mon={};obj.left=-1920;obj.top=-100;obj.want_cursor=True;obj._cursor_cache={}
        def draw(frame,left,top,cache,**kwargs):
            self.assertEqual((left,top),(-1920,-100));frame[1,2,:3]=200
            return True
        with patch.dict(ns,compose_cursor=draw,_get_cursor_state=lambda:(1,-1910,-90)):out=obj.grab()
        self.assertEqual(out[1,2,0],200);self.assertEqual(raw,bytes([35]*len(raw)))
        obj.want_cursor=False
        with patch.dict(ns,_get_cursor_state=lambda:self.fail('Cursor disabled')):self.assertTrue((obj.grab()==35).all())

    def test_pointer_only_motion_shape_hide_clip_and_no_trails(self):
        desktop=np.full((32,48,4),79,np.uint8)
        color=np.full((5,3,4),255,np.uint8)
        inverse=(color,np.full((5,3,1),255,np.uint8),1,2)
        solid=(color,None,2,2);shapes={1:inverse,2:solid}
        states=[(1,-1911,-94),(1,-1900,-84),(2,-1900,-84),(2,-1921,-101),
                (2,-1800,-30),(0,0,0),(0,0,0)]
        cap=ns['DesktopCapture'](1,lambda _:None);cap.left=-1920;cap.top=-100
        frames=iter([desktop]+[None]*(len(states)-1));cap._cam=SimpleNamespace(grab=lambda:next(frames))
        pointer=iter(states)
        with patch.dict(ns,_get_cursor_state=lambda:next(pointer),_cursor_bitmap=lambda h:shapes[h]):
            owned=None
            for i,state in enumerate(states):
                actual=cap.grab()
                if i==len(states)-1:self.assertIsNone(actual);continue
                if owned is None:owned=actual
                else:self.assertIs(actual,owned)
                expected=desktop.copy()
                if state[0]:
                    bitmap=shapes[state[0]]
                    ns['_blend_cursor_bitmap'](expected,bitmap,state[1]-cap.left-bitmap[2],state[2]-cap.top-bitmap[3])
                np.testing.assert_array_equal(actual,expected)
                self.assertTrue((desktop==79).all(),'Borrowed camera pixels were modified')
                saved=cap._cursor_cache.get('restore')
                if saved:self.assertLessEqual(saved[2].nbytes,5*3*4)

    def test_pointer_hide_and_disable_erase_last_shape_without_new_desktop(self):
        bitmap=(np.full((3,3,4),255,np.uint8),None,0,0)
        cap=ns['DesktopCapture'](1,lambda _:None)
        frames=iter([np.zeros((16,16,4),np.uint8),None,None,None,None,None])
        cap._cam=SimpleNamespace(grab=lambda:next(frames))
        with patch.dict(ns,_get_cursor_state=lambda:(1,5,6),_cursor_bitmap=lambda _:bitmap):
            self.assertTrue((cap.grab()[6:9,5:8,:3]==255).all())
            cap.want_cursor=False;self.assertTrue((cap.grab()==0).all());self.assertIsNone(cap.grab())
            cap.want_cursor=True;self.assertTrue((cap.grab()[6:9,5:8,:3]==255).all())
            with patch.dict(ns,_get_cursor_state=lambda:(0,0,0)):
                self.assertTrue((cap.grab()==0).all());self.assertIsNone(cap.grab())

    def test_new_desktop_replaces_old_pointer_patch(self):
        frames=[np.full((16,16,4),v,np.uint8) for v in (20,100)]
        cap=ns['DesktopCapture'](1,lambda _:None);source=iter(frames+[None])
        cap._cam=SimpleNamespace(grab=lambda:next(source));state=iter([(1,2,2),(1,10,10),(0,0,0)])
        bitmap=(np.full((3,3,4),255,np.uint8),None,0,0)
        with patch.dict(ns,_get_cursor_state=lambda:next(state),_cursor_bitmap=lambda _:bitmap):
            cap.grab();actual=cap.grab();self.assertTrue((actual[2:5,2:5]==100).all())
            self.assertTrue((cap.grab()==100).all())
        self.assertTrue((frames[0]==20).all());self.assertTrue((frames[1]==100).all())

    def test_cursor_errors_retry_and_never_disable_capture(self):
        logs=[];cap=ns['DesktopCapture'](1,logs.append)
        source=iter([np.zeros((16,16,4),np.uint8)]+[None]*5)
        cap._cam=SimpleNamespace(grab=lambda:next(source))
        bitmap=(np.full((3,3,4),255,np.uint8),None,0,0)
        with patch.dict(ns,_get_cursor_state=lambda:None):
            cap.grab();cap.grab();self.assertEqual(len(logs),1);self.assertTrue(cap.want_cursor)
        with patch.dict(ns,_get_cursor_state=lambda:(1,5,6),_cursor_bitmap=lambda _:None):
            cap.grab();self.assertTrue(cap.want_cursor)
        with patch.dict(ns,_get_cursor_state=lambda:(1,5,6),_cursor_bitmap=lambda _:bitmap):
            self.assertTrue((cap.grab()[6:9,5:8,:3]==255).all())
            self.assertIsNone(cap.grab())

    def test_no_pointer_poll_before_first_frame(self):
        cap=ns['DesktopCapture'](1,lambda _:None);cap._cam=SimpleNamespace(grab=lambda:None)
        with patch.dict(ns,_get_cursor_state=lambda:self.fail('No desktop yet')):self.assertIsNone(cap.grab())

@unittest.skipUnless(sys.platform=='win32','Native Win32 reference')
class NativeCursorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ns['_init_cursor_api']();cls.u=C.windll.user32;cls.g=C.windll.gdi32
        cls.u.LoadCursorW.argtypes=[C.c_void_p,C.c_void_p];cls.u.LoadCursorW.restype=C.c_void_p
        cls.u.CreateCursor.argtypes=[C.c_void_p,C.c_int,C.c_int,C.c_int,C.c_int,C.c_void_p,C.c_void_p];cls.u.CreateCursor.restype=C.c_void_p
        cls.u.CreateIconIndirect.argtypes=[C.c_void_p];cls.u.CreateIconIndirect.restype=C.c_void_p
        cls.u.DestroyCursor.argtypes=[C.c_void_p];cls.u.DestroyCursor.restype=C.c_int
        cls.u.DrawIconEx.argtypes=[C.c_void_p,C.c_int,C.c_int,C.c_void_p,C.c_int,C.c_int,C.c_uint,C.c_void_p,C.c_uint];cls.u.DrawIconEx.restype=C.c_int
        cls.g.CreateDIBSection.argtypes=[C.c_void_p,C.c_void_p,C.c_uint,C.c_void_p,C.c_void_p,C.c_uint];cls.g.CreateDIBSection.restype=C.c_void_p
        cls.g.SelectObject.argtypes=[C.c_void_p,C.c_void_p];cls.g.SelectObject.restype=C.c_void_p
        cls.g.CreateBitmap.argtypes=[C.c_int,C.c_int,C.c_uint,C.c_uint,C.c_void_p];cls.g.CreateBitmap.restype=C.c_void_p
        cls.g.GdiFlush.argtypes=[];cls.g.GdiFlush.restype=C.c_int

    def dib(self,w,h):
        bi=ns['_CURSOR_BMIH']();bi.biSize=C.sizeof(bi);bi.biWidth=w;bi.biHeight=-h;bi.biPlanes=1;bi.biBitCount=32
        ptr=C.c_void_p();handle=self.g.CreateDIBSection(None,C.byref(bi),0,C.byref(ptr),None,0)
        self.assertTrue(handle)
        arr=np.ctypeslib.as_array((C.c_ubyte*(w*h*4)).from_address(ptr.value)).reshape(h,w,4)
        return handle,arr

    def compare_gdi(self,cursor):
        bitmap=ns['_cursor_bitmap'](cursor);self.assertIsNotNone(bitmap)
        ch,cw=bitmap[0].shape[:2]
        for bg in (0,255,93):
            for x,y in ((7,5),(-cw//2,-ch//3),(76,70)):
                frame=np.full((80,96,4),bg,np.uint8);frame[::3,::2,:3]=[11,37,201];frame[:,:,3]=77
                expected_handle,expected=self.dib(96,80);expected[:]=frame
                dc=self.g.CreateCompatibleDC(None);self.assertTrue(dc);old=self.g.SelectObject(dc,expected_handle)
                try:
                    self.assertTrue(self.u.DrawIconEx(dc,x,y,cursor,cw,ch,0,None,3));self.g.GdiFlush()
                    ns['_blend_cursor_bitmap'](frame,bitmap,x,y)
                    delta=np.abs(frame[:,:,:3].astype(int)-expected[:,:,:3].astype(int))
                    self.assertLessEqual(int(delta.max()),1, (bg,x,y))
                    self.assertTrue((frame[:,:,3]==77).all())
                finally:
                    self.g.SelectObject(dc,old);self.g.DeleteObject(expected_handle);self.g.DeleteDC(dc)

    def test_system_arrow_ibeam_hand_and_resize(self):
        for identifier in (32512,32513,32649,32644):
            with self.subTest(cursor=identifier):
                cursor=self.u.LoadCursorW(None,identifier);self.assertTrue(cursor);self.compare_gdi(cursor)

    def test_monochrome_transparent_black_white_and_inverse(self):
        a=np.ones((32,32),np.uint8);x=np.zeros_like(a)
        a[5:15,5:15]=0;x[5:15,17:27]=1;a[17:27,5:15]=0;x[17:27,5:15]=1
        ab=C.create_string_buffer(np.packbits(a,axis=1).tobytes());xb=C.create_string_buffer(np.packbits(x,axis=1).tobytes())
        cursor=self.u.CreateCursor(None,7,9,32,32,ab,xb);self.assertTrue(cursor)
        try:self.compare_gdi(cursor)
        finally:self.u.DestroyCursor(cursor)

    def test_alpha_and_legacy_color_cursors(self):
        for alpha in (False,True):
            color,arr=self.dib(32,32);arr[:]=0
            arr[3:29,3:29]=[20,60,120,128 if alpha else 0]
            arr[8:15,8:15]=[30,90,160,255 if alpha else 0]
            bits=C.create_string_buffer(bytes([255]*128));mask=self.g.CreateBitmap(32,32,1,1,bits);self.assertTrue(mask)
            info=ns['_ICONINFO']();info.fIcon=0;info.xHotspot=6;info.yHotspot=8;info.hbmColor=color;info.hbmMask=mask
            cursor=self.u.CreateIconIndirect(C.byref(info));self.assertTrue(cursor)
            try:self.compare_gdi(cursor)
            finally:self.u.DestroyCursor(cursor);self.g.DeleteObject(color);self.g.DeleteObject(mask)

    def test_hotspot_negative_monitor_origin_and_transient_retry(self):
        cursor=self.u.LoadCursorW(None,32513);bitmap=ns['_cursor_bitmap'](cursor);cache={}
        def info(p):
            c=p._obj;c.flags=1;c.hCursor=cursor;c.ptScreenPos[0]=-1910;c.ptScreenPos[1]=-1070;return 1
        frame=np.full((64,64,4),240,np.uint8)
        with patch.object(self.u,'GetCursorInfo',side_effect=info),patch.dict(ns,_cursor_bitmap=lambda _:None):
            ns['compose_cursor'](frame,-1920,-1080,cache);self.assertNotIn('h',cache)
        expected=frame.copy();ns['_blend_cursor_bitmap'](expected,bitmap,10-bitmap[2],10-bitmap[3])
        with patch.object(self.u,'GetCursorInfo',side_effect=info):ns['compose_cursor'](frame,-1920,-1080,cache)
        np.testing.assert_array_equal(frame,expected);self.assertEqual(cache['h'],cursor)

if __name__=='__main__':unittest.main(verbosity=2)
