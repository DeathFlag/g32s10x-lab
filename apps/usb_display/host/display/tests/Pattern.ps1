# Drag the moving window manually. F11 toggles borderless full-screen, Escape exits.
param([Parameter(Mandatory)][string]$Log,[switch]$IsolatedLab)
$ErrorActionPreference='Stop'
if(!$IsolatedLab -or (Test-Path -LiteralPath $Log)){throw 'Guest only, use a fresh log'}
Add-Type -AssemblyName System.Windows.Forms,System.Drawing
Add-Type -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @"
using System;
using System.IO;
using System.Drawing;
using System.Windows.Forms;
using System.Runtime.InteropServices;
public class HubPattern : Form {
 [DllImport("kernel32.dll")] static extern ulong GetTickCount64();
 [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr p);
 [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr h);
 [DllImport("user32.dll")] static extern bool GetPointerType(uint id,out uint type);
 StreamWriter output;
 Timer timer=new Timer();
 Rectangle previous;
 int n;
 public static void ShowLab(string log){
  SetProcessDpiAwarenessContext(new IntPtr(-4));
  Application.Run(new HubPattern(log));
 }
 public HubPattern(string path){
  output=new StreamWriter(path,false);
  output.AutoFlush=true;
  Text="THE HUB   /   F11   /   Esc";DoubleBuffered=true;
  ClientSize=new Size(360,400);
  StartPosition=FormStartPosition.CenterScreen;
  BackColor=Color.FromArgb(13,33,53);
  timer.Interval=16;timer.Tick+=delegate{Invalidate();};timer.Start();
  KeyDown+=delegate(object s,KeyEventArgs e){
   if(e.KeyCode==Keys.Escape)Close();
   if(e.KeyCode!=Keys.F11)return;
   if(FormBorderStyle==FormBorderStyle.None){
    FormBorderStyle=FormBorderStyle.Sizable;Bounds=previous;
   }else{
    previous=Bounds;Rectangle r=Screen.FromControl(this).Bounds;
    FormBorderStyle=FormBorderStyle.None;Bounds=r;
   }
  };
  FormClosed+=delegate{timer.Dispose();output.Dispose();};
 }
 protected override void WndProc(ref Message m){
  if(output!=null&&m.Msg>=0x245&&m.Msg<=0x247){
   uint t;GetPointerType((uint)(m.WParam.ToInt64()&65535),out t);
   long p=m.LParam.ToInt64();
   output.WriteLine("{0},pointer,{1},{2},{3},{4}",GetTickCount64(),m.Msg,t,(short)p,(short)(p>>16));
  }
  base.WndProc(ref m);
 }
 protected override void OnPaint(PaintEventArgs e){
  n++;int w=ClientSize.Width,h=ClientSize.Height;
  var g=e.Graphics;
  using(Font f=new Font("Consolas",27,FontStyle.Bold))
   g.DrawString(n.ToString("D7"),f,Brushes.White,22,32);
  g.DrawString("THE HUB   480 x 854   Aa0Il1   F11",SystemFonts.MessageBoxFont,Brushes.White,22,98);
  for(int x=20;x<w-20;x+=4)g.DrawLine(Pens.White,x,135,x,163);
  g.FillEllipse(Brushes.Orange,16+(n*4)%Math.Max(1,w-80),h*2/3,42,42);
  foreach(Point p in new Point[]{new Point(15,15),new Point(w-15,15),new Point(15,h-15),new Point(w-15,h-15),new Point(w/2,h/2)})
    g.DrawEllipse(Pens.Turquoise,p.X-11,p.Y-11,22,22);
  if(n%10==1)output.WriteLine("{0},paint,{1},{2},{3},{4},{5},{6},{7}",GetTickCount64(),n,Screen.FromControl(this).DeviceName,Left,Top,w,h,GetDpiForWindow(Handle));
 }
}
"@
[HubPattern]::ShowLab($Log)
